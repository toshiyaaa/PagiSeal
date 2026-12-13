#include "core/pdf/Form.h"

#include "core/pdf/Appearance.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace pagiseal::pdf {

namespace {

// 値や名前を持つ辞書。子の部品だけの辞書なら、親をたどる
pdf_obj* ownerOf(fz_context* c, pdf_obj* widget)
{
    pdf_obj* o = widget;
    for (int i = 0; i < 20 && o && !pdf_dict_get(c, o, PDF_NAME(T)); ++i) {
        pdf_obj* parent = pdf_dict_get(c, o, PDF_NAME(Parent));
        if (!parent)
            break;
        o = parent;
    }
    return o;
}

int64_t colorOf(fz_context* c, pdf_obj* array)
{
    const int n = pdf_array_len(c, array);
    float v[3] = {0, 0, 0};
    if (n == 1)
        v[0] = v[1] = v[2] = pdf_array_get_real(c, array, 0);
    else if (n == 3)
        for (int i = 0; i < 3; ++i)
            v[i] = pdf_array_get_real(c, array, i);
    else if (n == 4) {
        const float k = 1 - pdf_array_get_real(c, array, 3);
        for (int i = 0; i < 3; ++i)
            v[i] = (1 - pdf_array_get_real(c, array, i)) * k;
    } else {
        return -1;
    }
    int64_t rgb = 0;
    for (const float x : v)
        rgb = rgb << 8 | int64_t(std::lround(std::clamp(x, 0.f, 1.f) * 255));
    return rgb;
}

std::string script(fz_context* c, pdf_obj* field, const char* key)
{
    char* text = nullptr;
    std::string result;
    guard(c, [&] {
        pdf_obj* js = pdf_dict_get(c, pdf_dict_gets(c, pdf_dict_get(c, field, PDF_NAME(AA)), key), PDF_NAME(JS));
        if (js)
            text = pdf_load_stream_or_string_as_utf8(c, js);
    });
    if (text) {
        result = text;
        fz_free(c, text);
    }
    return result;
}

Field readField(fz_context* c, pdf_annot* widget)
{
    Field f;
    int type = 0, flags = 0, options = 0, selected = 0;
    char* name = nullptr;
    const char *label = "", *value = "", *on = "", *state = "";
    pdf_obj *obj = nullptr, *owner = nullptr, *mk = nullptr;
    float da[4] = {0, 0, 0, 0};
    guard(c, [&] {
        obj = pdf_annot_obj(c, widget);
        owner = ownerOf(c, obj);
        f.id = pdf_to_num(c, obj);
        type = pdf_widget_type(c, widget);
        flags = pdf_field_flags(c, obj);
        f.area = pdf_bound_widget(c, widget);
        name = pdf_load_field_name(c, obj);
        label = pdf_field_label(c, obj);
        if (type == PDF_WIDGET_TYPE_TEXT || type == PDF_WIDGET_TYPE_COMBOBOX)
            value = pdf_field_value(c, obj);
        if (type == PDF_WIDGET_TYPE_CHECKBOX || type == PDF_WIDGET_TYPE_RADIOBUTTON) {
            on = pdf_to_name(c, pdf_button_field_on_state(c, obj));
            state = pdf_dict_get_name(c, obj, PDF_NAME(AS));
        }
        if (type == PDF_WIDGET_TYPE_COMBOBOX || type == PDF_WIDGET_TYPE_LISTBOX)
            options = pdf_choice_field_option_count(c, obj);
        if (type == PDF_WIDGET_TYPE_LISTBOX)
            selected = pdf_choice_widget_value(c, widget, nullptr);
        f.maxLength = pdf_to_int(c, pdf_dict_get_inheritable(c, obj, PDF_NAME(MaxLen)));
        f.align = pdf_to_int(c, pdf_dict_get_inheritable(c, obj, PDF_NAME(Q)));
        f.vertical = pdf_dict_get_bool(c, pdf_dict_gets(c, obj, "PagiSeal"), PDF_NAME(V));
        f.signedField = type == PDF_WIDGET_TYPE_SIGNATURE && pdf_widget_is_signed(c, widget);
        mk = pdf_dict_get(c, obj, PDF_NAME(MK));
        f.border = colorOf(c, pdf_dict_get(c, mk, PDF_NAME(BC)));
        f.fill = colorOf(c, pdf_dict_get(c, mk, PDF_NAME(BG)));
        const char* font = nullptr;
        int n = 0;
        pdf_annot_default_appearance(c, widget, &font, &f.fontSize, &n, da);
        if (n == 1)
            da[1] = da[2] = da[0];
    });
    f.name = name ? name : "";
    fz_free(c, name);
    f.label = label;
    f.value = value;
    f.onState = on;
    f.checked = *on && std::strcmp(on, state) == 0;
    if (type == PDF_WIDGET_TYPE_CHECKBOX || type == PDF_WIDGET_TYPE_RADIOBUTTON)
        f.value = f.checked ? f.onState : "Off";
    f.color = 0;
    for (int i = 0; i < 3; ++i)
        f.color = f.color << 8 | uint32_t(std::lround(std::clamp(da[i], 0.f, 1.f) * 255));
    switch (type) {
    case PDF_WIDGET_TYPE_CHECKBOX: f.type = FieldType::Check; break;
    case PDF_WIDGET_TYPE_RADIOBUTTON: f.type = FieldType::Radio; break;
    case PDF_WIDGET_TYPE_COMBOBOX: f.type = FieldType::Combo; break;
    case PDF_WIDGET_TYPE_LISTBOX: f.type = FieldType::List; break;
    case PDF_WIDGET_TYPE_BUTTON: f.type = FieldType::Button; break;
    case PDF_WIDGET_TYPE_SIGNATURE: f.type = FieldType::Signature; break;
    default: f.type = FieldType::Text;
    }
    f.readOnly = flags & PDF_FIELD_IS_READ_ONLY;
    f.required = flags & PDF_FIELD_IS_REQUIRED;
    if (f.type == FieldType::Text) {
        f.multiline = flags & PDF_TX_FIELD_IS_MULTILINE;
        f.password = flags & PDF_TX_FIELD_IS_PASSWORD;
        f.comb = (flags & PDF_TX_FIELD_IS_COMB) && f.maxLength > 0;
        f.calculate = script(c, owner, "C");
        f.format = script(c, owner, "F");
    }
    f.editable = f.type == FieldType::Combo && (flags & PDF_CH_FIELD_IS_EDIT);
    f.multiSelect = f.type == FieldType::List && (flags & PDF_CH_FIELD_IS_MULTI_SELECT);
    for (int i = 0; i < options; ++i) {
        const char *saved = "", *shown = "";
        guard(c, [&] {
            saved = pdf_choice_field_option(c, obj, 1, i);
            shown = pdf_choice_field_option(c, obj, 0, i);
        });
        f.options.emplace_back(saved ? saved : "", shown ? shown : "");
    }
    if (selected > 0) {
        std::vector<const char*> values(static_cast<size_t>(selected));
        guard(c, [&] { pdf_choice_widget_value(c, widget, values.data()); });
        for (const char* v : values)
            f.value += (f.value.empty() ? "" : "\n") + std::string(v);
    }
    return f;
}

pdf_annot* findWidget(fz_context* c, pdf_page* page, int id)
{
    for (pdf_annot* a = pdf_first_widget(c, page); a; a = pdf_next_widget(c, a))
        if (pdf_to_num(c, pdf_annot_obj(c, a)) == id)
            return a;
    fz_throw(c, FZ_ERROR_ARGUMENT, "field not found");
}

// 欄の見た目を作り直す。チェック欄は、入・切の両方を作る
void repaint(Document& document, pdf_annot* widget, Field f, const FieldPainter& painter, fz_matrix matrix)
{
    if (!painter || f.type == FieldType::Signature)
        return;
    fz_context* c = document.ctx();
    const bool toggles = f.type == FieldType::Check || f.type == FieldType::Radio;
    const bool checked = f.checked;
    const std::string state = checked ? f.onState : "Off";
    for (const bool on : {true, false}) {
        if (!toggles && !on)
            break;
        f.checked = toggles ? on : f.checked;
        if (toggles)
            f.value = on ? f.onState : "Off";
        const Appearance look = painter(f);
        const Placement p = place(look.width, look.height, {(f.area.x0 + f.area.x1) / 2, (f.area.y0 + f.area.y1) / 2}, 0, matrix);
        const char* name = toggles ? (on ? f.onState.c_str() : "Off") : nullptr;
        guard(c, [&] { writeAppearance(c, document.pdf(), widget, name, look, p.form); });
    }
    if (toggles)
        guard(c, [&] { pdf_dict_put_name(c, pdf_annot_obj(c, widget), PDF_NAME(AS), state.c_str()); });
}

bool isAscii(const std::string& s)
{
    return std::all_of(s.begin(), s.end(), [](char ch) { return static_cast<unsigned char>(ch) < 0x80; });
}

bool togglable(fz_context* c, pdf_annot* widget)
{
    const auto type = pdf_widget_type(c, widget);
    return type == PDF_WIDGET_TYPE_CHECKBOX || type == PDF_WIDGET_TYPE_RADIOBUTTON;
}

// MuPDF は、入・切を変えるたびにチェック欄の絵を自分のものに描き直す。元の絵を残す
void updateKeepingMarks(fz_context* c, pdf_page* page)
{
    pdf_obj* kept = nullptr;
    fz_var(kept);
    fz_try(c)
    {
        kept = pdf_new_array(c, page->doc, 8);
        for (pdf_annot* a = pdf_first_widget(c, page); a; a = pdf_next_widget(c, a)) {
            pdf_obj* looks = togglable(c, a) ? pdf_dict_get(c, pdf_dict_get(c, pdf_annot_obj(c, a), PDF_NAME(AP)), PDF_NAME(N)) : nullptr;
            pdf_array_push_drop(c, kept, looks && !pdf_is_stream(c, looks) ? pdf_copy_dict(c, looks) : pdf_new_dict(c, page->doc, 0));
        }
        pdf_update_page(c, page);
        int i = 0;
        for (pdf_annot* a = pdf_first_widget(c, page); a; a = pdf_next_widget(c, a), ++i)
            if (pdf_obj* looks = pdf_array_get(c, kept, i); pdf_dict_len(c, looks) > 0)
                pdf_dict_put(c, pdf_dict_get(c, pdf_annot_obj(c, a), PDF_NAME(AP)), PDF_NAME(N), looks);
    }
    fz_always(c) pdf_drop_obj(c, kept);
    fz_catch(c) fz_rethrow(c);
}

// 値を変えたあと、計算と見た目を反映する
void settle(Document& document, int changedPage, const std::string& name, const FieldPainter& painter)
{
    fz_context* c = document.ctx();
    pdf_document* doc = document.pdf();
    bool elsewhere = false;
    guard(c, [&] {
        pdf_obj* form = pdf_dict_getp(c, pdf_trailer(c, doc), "Root/AcroForm");
        elsewhere = pdf_array_len(c, pdf_dict_gets(c, form, "CO")) > 0;
        pdf_obj* field = pdf_lookup_field(c, pdf_dict_get(c, form, PDF_NAME(Fields)), name.c_str());
        elsewhere = elsewhere || pdf_array_len(c, pdf_dict_get(c, field, PDF_NAME(Kids))) > 1;
        // ほかのソフトが開くたびに見た目を作り直すと、字体が変わってしまう
        if (!form)
            return;
        pdf_dict_dels(c, form, "NeedAppearances");
        pdf_dict_dels(c, form, "XFA");
    });
    for (int i = 0; i < document.pageCount(); ++i) {
        if (i != changedPage && !elsewhere)
            continue;
        PageHandle page(c);
        fz_matrix matrix;
        loadPage(document, i, page, &matrix);
        std::vector<pdf_annot*> widgets;
        pdf_annot* widget = nullptr;
        guard(c, [&] { updateKeepingMarks(c, page.get()); });
        guard(c, [&] { widget = pdf_first_widget(c, page.get()); });
        while (widget) {
            const Field f = readField(c, widget);
            const bool text = f.type == FieldType::Text || f.type == FieldType::Combo || f.type == FieldType::List;
            // 計算や書式が決まった欄は、MuPDF が書式どおりに作った見た目を使う
            if (text && (!isAscii(f.value) || f.name == name || f.vertical) && f.format.empty())
                repaint(document, widget, f, painter, matrix);
            guard(c, [&] { widget = pdf_next_widget(c, widget); });
        }
    }
}

void setOnPage(Document& document, int number, int id, const std::string& value, const FieldPainter& painter, bool* accepted)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    fz_matrix matrix;
    loadPage(document, number, page, &matrix);
    pdf_annot* widget = nullptr;
    guard(c, [&] {
        pdf_enable_js(c, document.pdf()); // 計算・書式・入力の確認に使う
        widget = findWidget(c, page.get(), id);
    });
    const Field f = readField(c, widget);
    std::vector<std::string> chosen;
    if (f.type == FieldType::List)
        for (size_t at = 0; at <= value.size();) {
            const size_t end = std::min(value.find('\n', at), value.size());
            if (end > at)
                chosen.push_back(value.substr(at, end - at));
            at = end + 1;
        }
    std::vector<const char*> list;
    for (const std::string& s : chosen)
        list.push_back(s.c_str());
    int ok = 1;
    guard(c, [&] {
        if (f.type == FieldType::List)
            pdf_choice_widget_set_value(c, widget, int(list.size()), list.data());
        else if (f.type == FieldType::Combo)
            ok = pdf_set_choice_field_value(c, widget, value.c_str());
        else if (f.type == FieldType::Text)
            ok = pdf_set_text_field_value(c, widget, value.c_str());
        else if ((f.type == FieldType::Check || f.type == FieldType::Radio)
                 && f.checked != (value == f.onState || value == "On" || value == "Yes" || value == "1" || value == "true"))
            pdf_toggle_widget(c, widget);
    });
    *accepted = ok != 0;
    if (ok)
        settle(document, number, f.name, painter);
}

void putText(fz_context* c, pdf_obj* dict, pdf_obj* key, const std::string& text)
{
    if (text.empty())
        pdf_dict_del(c, dict, key);
    else
        pdf_dict_put_text_string(c, dict, key, text.c_str());
}

void putColor(fz_context* c, pdf_obj* dict, pdf_obj* key, int64_t color)
{
    if (color < 0) {
        pdf_dict_del(c, dict, key);
        return;
    }
    pdf_obj* array = pdf_dict_put_array(c, dict, key, 3);
    for (const int shift : {16, 8, 0})
        pdf_array_push_real(c, array, float(color >> shift & 255) / 255);
}

void putScript(fz_context* c, pdf_obj* field, const char* key, const std::string& text)
{
    pdf_obj* actions = pdf_dict_get(c, field, PDF_NAME(AA));
    if (text.empty()) {
        if (actions)
            pdf_dict_dels(c, actions, key);
        return;
    }
    if (!actions)
        actions = pdf_dict_put_dict(c, field, PDF_NAME(AA), 2);
    pdf_obj* action = pdf_dict_puts_dict(c, actions, key, 2);
    pdf_dict_put(c, action, PDF_NAME(S), PDF_NAME(JavaScript));
    pdf_dict_put_text_string(c, action, PDF_NAME(JS), text.c_str());
}

pdf_obj* ensureForm(fz_context* c, pdf_document* doc)
{
    pdf_obj* root = pdf_dict_get(c, pdf_trailer(c, doc), PDF_NAME(Root));
    pdf_obj* form = pdf_dict_get(c, root, PDF_NAME(AcroForm));
    if (!form) {
        form = pdf_new_dict(c, doc, 4);
        pdf_dict_put_drop(c, root, PDF_NAME(AcroForm), pdf_add_object_drop(c, doc, form));
        form = pdf_dict_get(c, root, PDF_NAME(AcroForm));
    }
    if (!pdf_dict_get(c, form, PDF_NAME(Fields)))
        pdf_dict_put_array(c, form, PDF_NAME(Fields), 8);
    pdf_obj* resources = pdf_dict_get(c, form, PDF_NAME(DR));
    if (!resources)
        resources = pdf_dict_put_dict(c, form, PDF_NAME(DR), 1);
    pdf_obj* fonts = pdf_dict_get(c, resources, PDF_NAME(Font));
    if (!fonts)
        fonts = pdf_dict_put_dict(c, resources, PDF_NAME(Font), 1);
    if (!pdf_dict_gets(c, fonts, "Helv")) {
        pdf_obj* font = pdf_dict_puts_dict(c, fonts, "Helv", 4);
        pdf_dict_put(c, font, PDF_NAME(Type), PDF_NAME(Font));
        pdf_dict_put(c, font, PDF_NAME(Subtype), PDF_NAME(Type1));
        pdf_dict_put_name(c, font, PDF_NAME(BaseFont), "Helvetica");
        pdf_dict_put(c, font, PDF_NAME(Encoding), PDF_NAME(WinAnsiEncoding));
    }
    if (!pdf_dict_get(c, form, PDF_NAME(DA)))
        pdf_dict_put_text_string(c, form, PDF_NAME(DA), "/Helv 0 Tf 0 g");
    return form;
}

int flagsOf(const Field& f)
{
    int flags = 0;
    const auto set = [&](bool on, int flag) { flags |= on ? flag : 0; };
    set(f.readOnly, PDF_FIELD_IS_READ_ONLY);
    set(f.required, PDF_FIELD_IS_REQUIRED);
    set(f.multiline, PDF_TX_FIELD_IS_MULTILINE);
    set(f.password, PDF_TX_FIELD_IS_PASSWORD);
    set(f.comb && f.maxLength > 0 && !f.multiline && !f.password, PDF_TX_FIELD_IS_COMB);
    set(f.type == FieldType::Radio, PDF_BTN_FIELD_IS_RADIO | PDF_BTN_FIELD_IS_NO_TOGGLE_TO_OFF);
    set(f.type == FieldType::Combo, PDF_CH_FIELD_IS_COMBO);
    set(f.type == FieldType::Combo && f.editable, PDF_CH_FIELD_IS_EDIT);
    set(f.type == FieldType::List && f.multiSelect, PDF_CH_FIELD_IS_MULTI_SELECT);
    return flags;
}

void putVertical(fz_context* c, pdf_obj* widget, bool on)
{
    if (!on) {
        pdf_dict_dels(c, widget, "PagiSeal");
        return;
    }
    pdf_dict_put_bool(c, pdf_dict_puts_dict(c, widget, "PagiSeal", 1), PDF_NAME(V), 1);
}

// 欄の決まり（owner）と、部品ごとの見た目の情報（widget）を書く
void writeField(fz_context* c, pdf_document* doc, pdf_obj* owner, pdf_obj* widget, const Field& f)
{
    pdf_obj* type = f.type == FieldType::Text                                        ? PDF_NAME(Tx)
                  : f.type == FieldType::Combo || f.type == FieldType::List          ? PDF_NAME(Ch)
                  : f.type == FieldType::Signature                                   ? PDF_NAME(Sig)
                                                                                     : PDF_NAME(Btn);
    pdf_dict_put(c, owner, PDF_NAME(FT), type);
    pdf_dict_put_int(c, owner, PDF_NAME(Ff), flagsOf(f));
    putText(c, owner, PDF_NAME(TU), f.label);
    if (f.type == FieldType::Text && f.maxLength > 0)
        pdf_dict_put_int(c, owner, PDF_NAME(MaxLen), f.maxLength);
    else
        pdf_dict_del(c, owner, PDF_NAME(MaxLen));
    if (f.type == FieldType::Combo || f.type == FieldType::List) {
        pdf_obj* options = pdf_dict_put_array(c, owner, PDF_NAME(Opt), int(f.options.size()));
        for (const auto& [saved, shown] : f.options) {
            pdf_obj* pair = pdf_array_push_array(c, options, 2);
            pdf_array_push_text_string(c, pair, saved.c_str());
            pdf_array_push_text_string(c, pair, shown.c_str());
        }
    }
    if (f.type == FieldType::Text) {
        putScript(c, owner, "C", f.calculate);
        putScript(c, owner, "F", f.format);
        // 計算する欄は、順番の一覧にも入れる
        pdf_obj* form = ensureForm(c, doc);
        pdf_obj* order = pdf_dict_gets(c, form, "CO");
        if (!order && !f.calculate.empty())
        {
            pdf_dict_puts_drop(c, form, "CO", pdf_new_array(c, doc, 4));
            order = pdf_dict_gets(c, form, "CO");
        }
        const int at = order ? pdf_array_find(c, order, owner) : -1;
        if (!f.calculate.empty() && at < 0)
            pdf_array_push(c, order, owner);
        if (f.calculate.empty() && at >= 0)
            pdf_array_delete(c, order, at);
    }
    char da[96];
    fz_snprintf(da, sizeof da, "/Helv %g Tf %g %g %g rg", f.fontSize, float(f.color >> 16 & 255) / 255, float(f.color >> 8 & 255) / 255,
                float(f.color & 255) / 255);
    pdf_dict_put_text_string(c, widget, PDF_NAME(DA), da);
    pdf_dict_put_int(c, widget, PDF_NAME(Q), f.align);
    putVertical(c, widget, f.vertical);
    pdf_obj* mk = pdf_dict_get(c, widget, PDF_NAME(MK));
    if (!mk)
        mk = pdf_dict_put_dict(c, widget, PDF_NAME(MK), 3);
    putColor(c, mk, PDF_NAME(BC), f.border);
    putColor(c, mk, PDF_NAME(BG), f.fill);
    if (f.type == FieldType::Check || f.type == FieldType::Radio)
        pdf_dict_put_text_string(c, mk, PDF_NAME(CA), f.type == FieldType::Check ? "4" : "l");
    if (f.type == FieldType::Button)
        putText(c, mk, PDF_NAME(CA), f.label);
    pdf_obj* border = pdf_dict_put_dict(c, widget, PDF_NAME(BS), 1);
    pdf_dict_put_int(c, border, PDF_NAME(W), f.border < 0 ? 0 : 1);
}

} // namespace

std::vector<Field> listFields(const Document& document, int number)
{
    fz_context* c = document.ctx();
    PageHandle page(c);
    pdf_annot* widget = nullptr;
    guard(c, [&] {
        page.ref() = pdf_load_page(c, document.pdf(), number);
        widget = pdf_first_widget(c, page.get());
    });
    std::vector<Field> fields;
    while (widget) {
        int flags = 0;
        guard(c, [&] { flags = pdf_dict_get_int(c, pdf_annot_obj(c, widget), PDF_NAME(F)); });
        if (!(flags & (PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW)))
            fields.push_back(readField(c, widget));
        guard(c, [&] { widget = pdf_next_widget(c, widget); });
    }
    return fields;
}

bool hasXfa(const Document& document)
{
    bool xfa = false;
    guard(document.ctx(), [&] { xfa = pdf_dict_getp(document.ctx(), pdf_trailer(document.ctx(), document.pdf()), "Root/AcroForm/XFA") != nullptr; });
    return xfa;
}

bool setFieldValue(Document& document, int page, int id, const std::string& value, const FieldPainter& painter)
{
    bool accepted = false;
    document.operation("Fill field", [&] { setOnPage(document, page, id, value, painter, &accepted); });
    return accepted;
}

void setFieldStyle(Document& document, int number, int id, float size, bool vertical, const FieldPainter& painter)
{
    fz_context* c = document.ctx();
    document.operation("Change field style", [&] {
        std::string name;
        {
            PageHandle page(c);
            fz_matrix matrix;
            loadPage(document, number, page, &matrix);
            pdf_annot* widget = nullptr;
            guard(c, [&] { widget = findWidget(c, page.get(), id); });
            name = readField(c, widget).name;
            guard(c, [&] {
                const char* font = nullptr;
                float old = 0, color[4] = {0, 0, 0, 0};
                int n = 0;
                pdf_annot_default_appearance(c, widget, &font, &old, &n, color);
                if (!font || !*font)
                    font = "Helv";
                char da[160];
                if (n == 3)
                    fz_snprintf(da, sizeof da, "/%s %g Tf %g %g %g rg", font, size, color[0], color[1], color[2]);
                else if (n == 4)
                    fz_snprintf(da, sizeof da, "/%s %g Tf %g %g %g %g k", font, size, color[0], color[1], color[2], color[3]);
                else
                    fz_snprintf(da, sizeof da, "/%s %g Tf %g g", font, size, color[0]);
                pdf_dict_put_text_string(c, pdf_annot_obj(c, widget), PDF_NAME(DA), da);
                putVertical(c, pdf_annot_obj(c, widget), vertical);
                pdf_annot_request_resynthesis(c, widget);
            });
        }
        settle(document, number, name, painter);
    });
}

void toggleField(Document& document, int number, int id)
{
    fz_context* c = document.ctx();
    document.operation("Toggle field", [&] {
        PageHandle page(c);
        fz_matrix matrix;
        loadPage(document, number, page, &matrix);
        pdf_annot* widget = nullptr;
        guard(c, [&] {
            pdf_enable_js(c, document.pdf());
            widget = findWidget(c, page.get(), id);
        });
        const std::string name = readField(c, widget).name;
        guard(c, [&] { pdf_toggle_widget(c, widget); });
        settle(document, number, name, {});
    });
}

void resetForm(Document& document)
{
    fz_context* c = document.ctx();
    document.operation("Reset form", [&] {
        guard(c, [&] {
            pdf_enable_js(c, document.pdf());
            pdf_reset_form(c, document.pdf(), nullptr, 1);
        });
        for (int i = 0; i < document.pageCount(); ++i) {
            PageHandle page(c);
            fz_matrix matrix;
            loadPage(document, i, page, &matrix);
            guard(c, [&] { pdf_update_page(c, page.get()); });
        }
    });
}

int fillForm(Document& document, const std::vector<std::pair<std::string, std::string>>& values, const FieldPainter& painter)
{
    int count = 0;
    document.operation("Fill form", [&] {
        std::set<std::string> done;
        for (int page = 0; page < document.pageCount(); ++page)
            for (const Field& f : listFields(document, page)) {
                const auto found = std::find_if(values.begin(), values.end(), [&](const auto& v) { return v.first == f.name; });
                const bool each = f.type == FieldType::Radio;
                if (found == values.end() || f.type == FieldType::Button || f.type == FieldType::Signature || (!each && done.count(f.name))
                    || (each && found->second != f.onState))
                    continue;
                bool accepted = false;
                setOnPage(document, page, f.id, found->second, painter, &accepted);
                done.insert(f.name);
                count += accepted;
            }
    });
    return count;
}

int addField(Document& document, int number, Field field, const FieldPainter& painter)
{
    fz_context* c = document.ctx();
    pdf_document* doc = document.pdf();
    std::replace(field.name.begin(), field.name.end(), '.', '_'); // 「.」は階層の区切りになる
    if (field.name.empty())
        field.name = "field";
    int id = 0;
    document.operation("Add field", [&] {
        PageHandle page(c);
        fz_matrix matrix;
        loadPage(document, number, page, &matrix);
        const fz_rect rect = fz_transform_rect(field.area, fz_invert_matrix(matrix));
        pdf_annot* widget = nullptr;
        const bool radio = field.type == FieldType::Radio;
        pdf_obj* group = nullptr;
        guard(c, [&] {
            pdf_obj* fields = pdf_dict_get(c, ensureForm(c, doc), PDF_NAME(Fields));
            pdf_obj* same = pdf_lookup_field(c, fields, field.name.c_str());
            if (radio && same && pdf_dict_get(c, same, PDF_NAME(Kids)))
                group = same;
        });
        if (!group) { // 同じ名前の欄があると、値が連動してしまう
            const std::string base = field.name;
            for (int n = 2;; ++n) {
                pdf_obj* same = nullptr;
                guard(c, [&] { same = pdf_lookup_field(c, pdf_dict_getp(c, pdf_trailer(c, doc), "Root/AcroForm/Fields"), field.name.c_str()); });
                if (!same)
                    break;
                field.name = base + "_" + std::to_string(n);
            }
        }
        if (field.onState.empty()) {
            int count = 0;
            guard(c, [&] { count = group ? pdf_array_len(c, pdf_dict_get(c, group, PDF_NAME(Kids))) : 0; });
            field.onState = radio ? std::to_string(count + 1) : "Yes";
        }
        guard(c, [&] {
            pdf_obj* fields = pdf_dict_get(c, ensureForm(c, doc), PDF_NAME(Fields));
            widget = pdf_create_annot_raw(c, page.get(), PDF_ANNOT_WIDGET);
            pdf_drop_annot(c, widget); // ページが持っている
            pdf_obj* obj = pdf_annot_obj(c, widget);
            id = pdf_to_num(c, obj);
            pdf_dict_put_rect(c, obj, PDF_NAME(Rect), rect);
            pdf_dict_put_int(c, obj, PDF_NAME(F), PDF_ANNOT_IS_PRINT);
            pdf_obj* owner = obj;
            if (radio) {
                if (!group) {
                    group = pdf_add_new_dict(c, doc, 4);
                    pdf_array_push_drop(c, fields, group);
                    pdf_dict_put_text_string(c, group, PDF_NAME(T), field.name.c_str());
                    pdf_dict_put_array(c, group, PDF_NAME(Kids), 4);
                    pdf_dict_put(c, group, PDF_NAME(V), PDF_NAME(Off));
                }
                pdf_array_push(c, pdf_dict_get(c, group, PDF_NAME(Kids)), obj);
                pdf_dict_put(c, obj, PDF_NAME(Parent), group);
                owner = group;
            } else {
                pdf_dict_put_text_string(c, obj, PDF_NAME(T), field.name.c_str());
                pdf_array_push(c, fields, obj);
                if (field.type == FieldType::Check)
                    pdf_dict_put(c, obj, PDF_NAME(V), PDF_NAME(Off));
            }
            writeField(c, doc, owner, obj, field);
            if (!pdf_dict_gets(c, page->obj, "Tabs"))
                pdf_dict_puts(c, page->obj, "Tabs", PDF_NAME(R)); // Tab キーで、上の行から順に移る
        });
        field.id = id;
        field.checked = false;
        repaint(document, widget, field, painter, matrix);
    });
    return id;
}

void updateField(Document& document, int number, const Field& given, const FieldPainter& painter)
{
    fz_context* c = document.ctx();
    document.operation("Change field", [&] {
        PageHandle page(c);
        fz_matrix matrix;
        loadPage(document, number, page, &matrix);
        pdf_annot* widget = nullptr;
        guard(c, [&] { widget = findWidget(c, page.get(), given.id); });
        Field field = given;
        const Field before = readField(c, widget);
        field.type = before.type;
        field.value = before.value;
        field.checked = before.checked;
        field.onState = before.onState;
        if (field.name != before.name) // 階層のある名前は、変えないかぎりそのまま残す
            std::replace(field.name.begin(), field.name.end(), '.', '_');
        guard(c, [&] {
            pdf_obj* obj = pdf_annot_obj(c, widget);
            pdf_obj* owner = ownerOf(c, obj);
            pdf_dict_put_rect(c, obj, PDF_NAME(Rect), fz_transform_rect(field.area, fz_invert_matrix(matrix)));
            if (field.name != before.name && !field.name.empty()) {
                pdf_obj* fields = pdf_dict_getp(c, pdf_trailer(c, document.pdf()), "Root/AcroForm/Fields");
                if (pdf_lookup_field(c, fields, field.name.c_str()))
                    fz_throw(c, FZ_ERROR_ARGUMENT, "同じ名前の欄があります");
                pdf_dict_put_text_string(c, owner, PDF_NAME(T), field.name.c_str());
            }
            writeField(c, document.pdf(), owner, obj, field);
        });
        repaint(document, widget, field, painter, matrix);
    });
}

void deleteField(Document& document, int number, int id)
{
    fz_context* c = document.ctx();
    document.operation("Delete field", [&] {
        PageHandle page(c);
        fz_matrix matrix;
        loadPage(document, number, page, &matrix);
        guard(c, [&] { pdf_delete_annot(c, page.get(), findWidget(c, page.get(), id)); });
    });
}

// ---- 記入欄の候補

void orderFields(Document& document, int number, const std::vector<int>& ids)
{
    fz_context* c = document.ctx();
    document.operation("Order fields", [&] {
        PageHandle page(c);
        fz_matrix matrix;
        loadPage(document, number, page, &matrix);
        guard(c, [&] {
            pdf_obj* annots = pdf_dict_get(c, page->obj, PDF_NAME(Annots));
            // 欄が入っている場所だけを、新しい順に入れ直す。ほかの注釈の重なり順は変えない
            const int count = pdf_array_len(c, annots);
            size_t next = 0;
            for (int i = 0; i < count && next < ids.size(); ++i) {
                const int id = pdf_to_num(c, pdf_array_get(c, annots, i));
                bool listed = false;
                for (const int each : ids)
                    listed = listed || each == id;
                if (listed)
                    pdf_array_put_drop(c, annots, i, pdf_new_indirect(c, document.pdf(), ids[next++], 0));
            }
            pdf_dict_puts_drop(c, page->obj, "Tabs", pdf_new_name(c, "W"));
        });
    });
}

std::vector<Field> findFieldPlaces(const Document& document, int page)
{
    constexpr float kDpi = 144, kScale = kDpi / 72;
    const Image image = document.render(page, kDpi);
    const int w = image.width, h = image.height;
    std::vector<Field> found;
    std::vector<unsigned char> ink(size_t(w) * size_t(h));
    for (size_t i = 0; i < ink.size(); ++i)
        ink[i] = (image.rgb[i * 3] * 3 + image.rgb[i * 3 + 1] * 6 + image.rgb[i * 3 + 2]) / 10 < 190;
    const std::vector<TextChar> chars = document.textChars(page);
    const std::vector<Field> existing = listFields(document, page);
    const auto hits = [](const fz_rect& a, const fz_rect& b) { return !fz_is_empty_rect(fz_intersect_rect(a, b)); };
    const auto add = [&](FieldType type, fz_rect r) {
        for (const Field& f : existing)
            if (hits(f.area, r))
                return;
        for (const Field& f : found)
            if (hits(f.area, r))
                return;
        Field f;
        f.type = type;
        f.area = r;
        f.border = -1;
        f.multiline = type == FieldType::Text && r.y1 - r.y0 > 45;
        found.push_back(f);
    };

    for (const TextChar& ch : chars)
        if (ch.code == 0x25A1 || ch.code == 0x2610 || ch.code == 0x25FB) // □ ☐ ◻
            add(FieldType::Check, fz_expand_rect(fz_rect_from_quad(ch.quad), -0.5f));

    // 線で囲まれ、中に何もない長方形
    std::vector<unsigned char> seen(ink.size());
    std::vector<int> stack;
    for (int start = 0; start < int(ink.size()); ++start) {
        if (ink[size_t(start)] || seen[size_t(start)])
            continue;
        int x0 = w, y0 = h, x1 = -1, y1 = -1;
        long area = 0;
        stack.assign(1, start);
        seen[size_t(start)] = 1;
        while (!stack.empty()) {
            const int at = stack.back(), x = at % w, y = at / w;
            stack.pop_back();
            ++area;
            x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
            const int next[4] = {x > 0 ? at - 1 : -1, x + 1 < w ? at + 1 : -1, at - w, y + 1 < h ? at + w : -1};
            for (const int n : next)
                if (n >= 0 && !ink[size_t(n)] && !seen[size_t(n)]) {
                    seen[size_t(n)] = 1;
                    stack.push_back(n);
                }
        }
        if (x0 == 0 || y0 == 0 || x1 == w - 1 || y1 == h - 1)
            continue;
        const float bw = float(x1 - x0 + 1) / kScale, bh = float(y1 - y0 + 1) / kScale;
        if (float(area) < 0.96f * float(x1 - x0 + 1) * float(y1 - y0 + 1))
            continue;
        const fz_rect r = fz_expand_rect({float(x0) / kScale, float(y0) / kScale, float(x1 + 1) / kScale, float(y1 + 1) / kScale}, -1);
        // 「口」「日」などの文字の中を、欄と間違えない
        const fz_point middle{(r.x0 + r.x1) / 2, (r.y0 + r.y1) / 2};
        if (std::any_of(chars.begin(), chars.end(), [&](const TextChar& ch) { return fz_is_point_inside_rect(middle, fz_rect_from_quad(ch.quad)); }))
            continue;
        if (bw >= 24 && bh >= 9)
            add(FieldType::Text, r);
        else if (bw >= 7 && bw <= 20 && bh >= 7 && bh <= 20 && std::fabs(bw - bh) < 2)
            add(FieldType::Check, fz_expand_rect(r, 1));
    }

    // 下線だけの記入欄（上に文字がなく、両端に縦の線がないもの）
    for (int y = int(14 * kScale); y < h - 2; ++y)
        for (int x = 0; x < w;) {
            int end = x;
            while (end < w && ink[size_t(y) * size_t(w) + size_t(end)])
                ++end;
            const int length = end - x;
            if (length >= int(40 * kScale) && length < w * 7 / 10) {
                const auto blank = [&](int fromX, int toX, int fromY, int toY) {
                    for (int yy = std::max(0, fromY); yy < std::min(h, toY); ++yy)
                        for (int xx = std::max(0, fromX); xx < std::min(w, toX); ++xx)
                            if (ink[size_t(yy) * size_t(w) + size_t(xx)])
                                return false;
                    return true;
                };
                if (blank(x - 2, end + 2, y - int(13 * kScale), y - 1) && blank(x - 2, end + 2, y + int(2 * kScale), y + int(5 * kScale)))
                    add(FieldType::Text, {float(x) / kScale, float(y) / kScale - 13, float(end) / kScale, float(y) / kScale - 0.5f});
            }
            x = std::max(end, x + 1);
        }
    std::sort(found.begin(), found.end(), [](const Field& a, const Field& b) {
        return std::fabs(a.area.y0 - b.area.y0) > 4 ? a.area.y0 < b.area.y0 : a.area.x0 < b.area.x0;
    });

    // 左か上にある文字を、欄の名前にする
    for (size_t i = 0; i < found.size(); ++i) {
        Field& f = found[i];
        std::string name;
        float nearest = f.type == FieldType::Check ? -1 : 1e9f;
        std::vector<const TextChar*> line;
        const auto flush = [&] {
            if (line.empty())
                return;
            fz_rect r = fz_empty_rect;
            for (const TextChar* ch : line)
                r = fz_union_rect(r, fz_rect_from_quad(ch->quad));
            const float middle = (r.y0 + r.y1) / 2;
            float d = -1;
            if (middle > f.area.y0 - 2 && middle < f.area.y1 + 2 && r.x1 <= f.area.x0 + 3)
                d = f.area.x0 - r.x1;
            else if (r.y1 <= f.area.y0 + 2 && r.x0 < f.area.x1 && r.x1 > f.area.x0)
                d = 100 + f.area.y0 - r.y1;
            if (d >= 0 && d < nearest) {
                nearest = d;
                name.clear();
                for (const TextChar* ch : line)
                    if (ch->code > ' ' && ch->code != 0x3000 && ch->code != U'：' && ch->code != ':' && ch->code != '.') {
                        char buffer[8];
                        name.append(buffer, size_t(fz_runetochar(buffer, int(ch->code))));
                    }
            }
            line.clear();
        };
        const TextChar* last = nullptr;
        for (const TextChar& ch : chars) {
            // 表の列のように、大きく離れた文字は別のまとまりとみなす
            if (last && !line.empty() && ch.quad.ll.x - last->quad.lr.x > 8)
                flush();
            line.push_back(&ch);
            last = &ch;
            if (ch.lineEnd)
                flush();
        }
        flush();
        if (name.size() > 60)
            name.clear();
        f.name = !name.empty() ? name : (f.type == FieldType::Check ? "チェック" : "記入欄") + std::to_string(i + 1);
    }
    return found;
}

} // namespace pagiseal::pdf
