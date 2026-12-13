#include "app/SignTools.h"

#include "app/DocumentTab.h"
#include "app/EditLayer.h"
#include "app/PageView.h"
#include "app/StampLibrary.h"
#include "core/stamp/DateText.h"
#include "core/stamp/MarkSpec.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace pagiseal::app {

using pdf::Trust;

namespace {

class SignTools {
    Q_DECLARE_TR_FUNCTIONS(SignTools)
};

QString certificateFilter() { return SignTools::tr("証明書ファイル") + " (*.p12 *.pfx)"; }

QString day(int64_t t) { return QDateTime::fromSecsSinceEpoch(t).toString("yyyy/MM/dd"); }
QString moment(int64_t t) { return QDateTime::fromSecsSinceEpoch(t).toString("yyyy/MM/dd HH:mm:ss"); }

QStringList knownCertificates()
{
    QStringList files = QSettings().value("sign/files").toStringList();
    files.removeIf([](const QString& f) { return !QFileInfo::exists(f); });
    return files;
}

void rememberCertificate(const QString& file)
{
    QStringList files = knownCertificates();
    files.removeAll(file);
    files.prepend(file);
    QSettings().setValue("sign/files", files.mid(0, 8));
}

void doSign(const ToolContext& tools, std::optional<std::pair<int, pdf::Field>> chosenField)
{
    const QString title = SignTools::tr("電子署名");
    std::vector<pdf::SignaturePlace> places;
    tools.tab->perform([&](pdf::Document& d) { places = pdf::emptySignatureFields(d); });

    ToolDialog dialog(tools.window, title, SignTools::tr("次へ"));
    QFormLayout* rows = dialog.rows();
    auto* file = new QComboBox;
    file->setMinimumWidth(330);
    const auto refresh = [file] {
        file->clear();
        for (const QString& f : knownCertificates())
            file->addItem(QFileInfo(f).fileName(), f);
        file->addItem(SignTools::tr("証明書ファイルを選ぶ…"), "choose");
        file->addItem(SignTools::tr("自分用の証明書を新しく作る…"), "create");
        file->setCurrentIndex(0);
    };
    refresh();
    if (file->count() == 2)
        file->setCurrentIndex(-1);
    file->setPlaceholderText(SignTools::tr("選んでください"));
    QObject::connect(file, &QComboBox::activated, &dialog, [&, refresh](int i) {
        const QString kind = file->itemData(i).toString();
        if (kind == "create") {
            createCertificate(tools);
        } else if (kind == "choose") {
            if (const QString f = QFileDialog::getOpenFileName(&dialog, title, QDir::homePath(), certificateFilter()); !f.isEmpty())
                rememberCertificate(f);
        } else {
            return;
        }
        refresh();
        if (file->count() == 2)
            file->setCurrentIndex(-1);
    });
    rows->addRow(SignTools::tr("証明書"), file);
    auto* password = new QLineEdit;
    password->setEchoMode(QLineEdit::Password);
    rows->addRow(SignTools::tr("証明書のパスワード"), password);

    const StampLibrary::Profile profile = StampLibrary::profile();
    auto* name = new QLineEdit(profile.name);
    name->setPlaceholderText(SignTools::tr("空なら証明書の名前"));
    rows->addRow(SignTools::tr("署名する人"), name);
    QSettings settings;
    auto* reason = new QLineEdit(settings.value("sign/reason").toString());
    reason->setPlaceholderText(SignTools::tr("例：内容を承認しました（空でもよい）"));
    rows->addRow(SignTools::tr("理由"), reason);
    auto* location = new QLineEdit(settings.value("sign/location").toString());
    rows->addRow(SignTools::tr("場所"), location);

    auto* place = new QComboBox;
    if (chosenField)
        place->addItem(SignTools::tr("選んだ署名欄「%1」").arg(QString::fromStdString(chosenField->second.name)), -3);
    place->addItem(SignTools::tr("紙面を囲んで決める"), -1);
    for (size_t i = 0; i < places.size(); ++i)
        place->addItem(SignTools::tr("%1 ページの署名欄「%2」").arg(places[i].page + 1).arg(QString::fromStdString(places[i].name)), int(i));
    place->addItem(SignTools::tr("紙面には出さない"), -2);
    rows->addRow(SignTools::tr("署名を置く場所"), place);
    auto* seal = new QComboBox;
    seal->addItem(SignTools::tr("なし（文字だけ）"), QString());
    for (const stamp::StampTemplate& s : tools.stamps->all())
        seal->addItem(s.name, s.id);
    seal->setCurrentIndex(std::max(0, seal->findData(settings.value("sign/stamp").toString())));
    rows->addRow(SignTools::tr("印影"), seal);
    auto* words = new QCheckBox(SignTools::tr("名前・日時・理由の文字も入れる"));
    words->setChecked(settings.value("sign/words", true).toBool());
    rows->addRow(QString(), words);

    auto* server = new QLineEdit(settings.value("sign/server").toString());
    server->setPlaceholderText(SignTools::tr("契約している時刻認証局の URL（空なら、この PC の時刻）"));
    rows->addRow(SignTools::tr("時刻認証局"), server);
    auto* longTerm = new QCheckBox(SignTools::tr("長期保管用に、証明書が有効だった証拠も入れる（インターネットに接続します）"));
    longTerm->setChecked(settings.value("sign/longTerm", false).toBool());
    rows->addRow(QString(), longTerm);
    dialog.addNote(SignTools::tr("署名した PDF は、別のファイルに保存します。署名のあとに内容を変えると、署名は無効になります。"));

    pdf::SignRequest request;
    pdf::IdentityInfo identity;
    dialog.check = [&] {
        const QString chosen = file->currentData().toString();
        if (chosen.isEmpty() || chosen == "choose" || chosen == "create") {
            showInfo(&dialog, title, SignTools::tr("証明書を選んでください"));
            return false;
        }
        try {
            request.identity = toBytes(readFile(chosen));
            request.password = password->text().toStdString();
            identity = pdf::readIdentity(request.identity, request.password);
        } catch (const pdf::PasswordError&) {
            showInfo(&dialog, title, SignTools::tr("証明書のパスワードが違います"));
            return false;
        } catch (const std::exception& e) {
            QMessageBox::warning(&dialog, title, QString::fromUtf8(e.what()));
            return false;
        }
        const int64_t now = QDateTime::currentSecsSinceEpoch();
        if (identity.until < now || identity.from > now) {
            showInfo(&dialog, title, SignTools::tr("この証明書の有効期間は %1 〜 %2 です。今は使えません").arg(day(identity.from), day(identity.until)));
            return false;
        }
        const QUrl url(server->text().trimmed());
        if (!url.isEmpty() && url.scheme() != "http" && url.scheme() != "https") {
            showInfo(&dialog, title, SignTools::tr("時刻認証局の URL は、http:// か https:// で始めてください"));
            return false;
        }
        rememberCertificate(chosen);
        return true;
    };
    if (!dialog.run())
        return;
    settings.setValue("sign/reason", reason->text());
    settings.setValue("sign/location", location->text());
    settings.setValue("sign/stamp", seal->currentData());
    settings.setValue("sign/words", words->isChecked());
    settings.setValue("sign/server", server->text().trimmed());
    settings.setValue("sign/longTerm", longTerm->isChecked());

    request.name = (name->text().trimmed().isEmpty() ? QString::fromStdString(identity.name) : name->text().trimmed()).toStdString();
    request.reason = reason->text().trimmed().toStdString();
    request.location = location->text().trimmed().toStdString();
    request.timestampUrl = server->text().trimmed().toStdString();
    request.validationData = longTerm->isChecked();
    if (!request.timestampUrl.empty() || request.validationData)
        request.http = webRequest();

    const std::optional<stamp::StampTemplate> stamp = tools.stamps->find(seal->currentData().toString());
    stamp::StampValues values{QDateTime::currentDateTime(), QString::fromStdString(request.name), profile.department, profile.company, QFileInfo(tools.tab->path()).completeBaseName(), 1};
    const bool withWords = words->isChecked() || !stamp;
    const auto finish = [tools, title, stamp, given = values, withWords](pdf::SignRequest r) {
        const QString path = askOutput(tools, SignTools::tr("署名した PDF を保存"), SignTools::tr("_署名済み"), SignTools::tr("PDF ファイル (*.pdf)"), ".pdf");
        if (path.isEmpty())
            return;
        const QSizeF size(r.area.x1 - r.area.x0, r.area.y1 - r.area.y0);
        if (!size.isEmpty()) {
            stamp::StampValues values = given;
            values.when = QDateTime::currentDateTime(); // 見た目の日時は、署名する時刻に合わせる
            QStringList lines;
            if (withWords) {
                lines << values.name << values.when.toString("yyyy/MM/dd HH:mm:ss");
                if (!r.reason.empty())
                    lines << QString::fromStdString(r.reason);
                if (!r.location.empty())
                    lines << QString::fromStdString(r.location);
            }
            r.look = signatureLook(size, stamp, values, lines).appearance();
        }
        const QString error = tools.tab->perform([&](pdf::Document& d) { pdf::signDocument(d, toPath(path), r); });
        if (!error.isEmpty()) {
            QMessageBox::warning(tools.window, title, SignTools::tr("署名できませんでした。\n%1").arg(error));
            return;
        }
        tools.open(path);
    };
    const int where = place->currentData().toInt();
    if (where == -3) {
        request.page = chosenField->first;
        request.field = chosenField->second.id;
        request.area = chosenField->second.area;
        finish(request);
    } else if (where == -2) {
        finish(request);
    } else if (where >= 0) {
        request.page = places[size_t(where)].page;
        request.field = places[size_t(where)].field;
        request.area = places[size_t(where)].area;
        finish(request);
    } else {
        tools.tab->view()->editing()->askArea([request, finish, stamp, withWords](int page, const QRectF& area) mutable {
            QSizeF size = area.size();
            if (size.width() < 10 || size.height() < 10)
                size = withWords ? QSizeF(190, 60) : QSizeF(stamp->width, stamp->height) * stamp::kPointsPerMm;
            request.page = page;
            request.area = {float(area.left()), float(area.top()), float(area.left() + size.width()), float(area.top() + size.height())};
            // 紙面をクリックした処理が終わってから、保存先を聞く
            QMetaObject::invokeMethod(qApp, [request, finish]() mutable { finish(request); }, Qt::QueuedConnection);
        });
    }
}

QString trustFolder()
{
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/trusted";
    QDir().mkpath(folder);
    return folder;
}

QString trustText(const pdf::SignatureInfo& s)
{
    switch (s.trust) {
    case Trust::Trusted: return SignTools::tr("信頼できる認証局の証明書です");
    case Trust::SelfSigned: return SignTools::tr("本人が自分で作った証明書です。本当にその人かどうかは、証明書だけでは分かりません");
    case Trust::UnknownIssuer: return SignTools::tr("この PC が知らない認証局の証明書です。本当にその人かどうかを確認できません");
    case Trust::Expired: return SignTools::tr("証明書の有効期限が切れています");
    case Trust::NotYetValid: return SignTools::tr("証明書の有効期間が、まだ始まっていません");
    case Trust::Revoked: return SignTools::tr("証明書が取り消されています");
    case Trust::Unknown: break;
    }
    return SignTools::tr("証明書を確認できませんでした");
}

} // namespace

void signPdf(const ToolContext& tools) { doSign(tools, std::nullopt); }

void signField(const ToolContext& tools, int page, const pdf::Field& field)
{
    if (field.signedField)
        showSignatures(tools);
    else
        doSign(tools, std::pair{page, field});
}

void createCertificate(const ToolContext& tools)
{
    const QString title = SignTools::tr("自分用の証明書を作る");
    ToolDialog dialog(tools.window, title, SignTools::tr("作る"));
    const StampLibrary::Profile profile = StampLibrary::profile();
    auto* name = new QLineEdit(profile.name);
    auto* company = new QLineEdit(profile.company);
    auto* mail = new QLineEdit;
    auto *password = new QLineEdit, *again = new QLineEdit;
    password->setEchoMode(QLineEdit::Password);
    again->setEchoMode(QLineEdit::Password);
    auto* years = new QSpinBox;
    years->setRange(1, 10);
    years->setValue(5);
    years->setSuffix(SignTools::tr(" 年"));
    dialog.rows()->addRow(SignTools::tr("氏名"), name);
    dialog.rows()->addRow(SignTools::tr("会社・団体"), company);
    dialog.rows()->addRow(SignTools::tr("メールアドレス（空でもよい）"), mail);
    dialog.rows()->addRow(SignTools::tr("使える期間"), years);
    dialog.rows()->addRow(SignTools::tr("パスワード"), password);
    dialog.rows()->addRow(SignTools::tr("もう一度"), again);
    dialog.addNote(SignTools::tr("自分で作った証明書では、「署名のあとに内容が変わっていないこと」を確かめられます。"
                                 "\nただし、本人であることは証明されません。相手のソフトでは、初めは「信頼できない」と表示されます。"
                                 "\n取引先との契約などで本人の証明が必要なときは、認証局が発行した証明書を使ってください。"));
    dialog.check = [&] {
        const QString problem = name->text().trimmed().isEmpty() ? SignTools::tr("氏名を入れてください")
                              : password->text().size() < 8     ? SignTools::tr("パスワードは 8 文字以上にしてください")
                              : password->text() != again->text() ? SignTools::tr("2 つのパスワードが違います")
                                                                  : QString();
        if (!problem.isEmpty())
            showInfo(&dialog, title, problem);
        return problem.isEmpty();
    };
    if (!dialog.run())
        return;
    QString path = QFileDialog::getSaveFileName(tools.window, SignTools::tr("証明書の保存先"), QDir::homePath() + '/' + name->text().simplified().remove(u' ') + ".p12", certificateFilter());
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".p12";
    try {
        writeFile(path, toByteArray(pdf::createIdentity(name->text().trimmed().toStdString(), company->text().trimmed().toStdString(), mail->text().trimmed().toStdString(),
                                                        password->text().toStdString(), years->value())));
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
        rememberCertificate(path);
        showInfo(tools.window, title, SignTools::tr("証明書を作りました。\nこのファイルとパスワードは、印鑑と同じように大切に保管し、人に渡さないでください。\n%1").arg(QDir::toNativeSeparators(path)));
    } catch (const std::exception& e) {
        QMessageBox::warning(tools.window, title, QString::fromUtf8(e.what()));
    }
}

stamp::Drawing signatureLook(QSizeF size, const std::optional<stamp::StampTemplate>& stamp, const stamp::StampValues& values, const QStringList& lines)
{
    stamp::Drawing d;
    d.size = size;
    double left = 2;
    if (stamp) {
        const stamp::Drawing seal = stamp::render(*stamp, values);
        const double width = lines.isEmpty() ? size.width() : size.width() * 0.45;
        const double k = std::min(width / seal.size.width(), size.height() / seal.size.height());
        const QTransform t(k, 0, 0, k, (width - seal.size.width() * k) / 2, (size.height() - seal.size.height() * k) / 2);
        for (stamp::Drawing::Shape s : seal.shapes) {
            s.path = t.map(s.path);
            s.width *= k;
            d.shapes.push_back(std::move(s));
        }
        for (stamp::Drawing::Picture p : seal.pictures) {
            p.area = t.mapRect(p.area);
            d.pictures.push_back(std::move(p));
        }
        d.holes = t.map(seal.holes);
        left = width + 3;
    }
    if (lines.isEmpty())
        return d;
    // 名前を大きく、ほかを小さくして、入る大きさを探す
    const double room = size.width() - left - 2;
    stamp::MarkStyle style;
    style.color = QColor(0x22, 0x22, 0x22);
    for (double scale = 14; scale >= 3; scale -= 0.5) {
        std::vector<stamp::Drawing> parts;
        double height = 0;
        bool fits = true;
        for (qsizetype i = 0; i < lines.size(); ++i) {
            style.fontSize = i == 0 ? scale : scale * 0.65;
            parts.push_back(stamp::drawText(lines[i], style, i == 0 ? 0 : room));
            fits = fits && parts.back().size.width() <= room + 0.5;
            height += parts.back().size.height() - (i ? 4 : 2);
        }
        if ((!fits || height > size.height()) && scale > 3)
            continue;
        double y = (size.height() - height) / 2 - 1;
        for (const stamp::Drawing& p : parts) {
            for (stamp::Drawing::Shape s : p.shapes) {
                s.path.translate(left, y);
                d.shapes.push_back(std::move(s));
            }
            y += p.size.height() - 4;
        }
        break;
    }
    return d;
}

pdf::HttpRequest webRequest()
{
    return [](const std::string& address, const std::string& type, const pdf::Bytes& body) -> pdf::Bytes {
        const QUrl url(QString::fromStdString(address));
        if (url.scheme() != "http" && url.scheme() != "https")
            throw std::runtime_error(SignTools::tr("対応していない宛先です：%1").arg(url.toString()).toStdString());
        QNetworkAccessManager network; // 裏のスレッドの中だけで使う
        QNetworkRequest request(url);
        request.setTransferTimeout(20000);
        request.setHeader(QNetworkRequest::UserAgentHeader, "PagiSeal");
        if (!type.empty())
            request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArray::fromStdString(type));
        QNetworkReply* reply = body.empty() ? network.get(request) : network.post(request, toByteArray(body));
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        constexpr qint64 kLimit = 20'000'000;
        QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64) {
            if (got > kLimit)
                reply->abort();
        });
        if (!reply->isFinished())
            loop.exec();
        const std::unique_ptr<QNetworkReply> owner(reply);
        if (reply->error() != QNetworkReply::NoError)
            throw std::runtime_error(SignTools::tr("%1 に接続できませんでした：%2").arg(url.host(), reply->errorString()).toStdString());
        return toBytes(reply->readAll());
    };
}

std::vector<std::string> trustedCertificates()
{
    std::vector<std::string> all;
    const QDir folder(trustFolder());
    for (const QString& name : folder.entryList({"*.pem"}, QDir::Files))
        try {
            all.push_back(readFile(folder.filePath(name)).toStdString());
        } catch (const std::exception&) {
        }
    return all;
}

Verdict judge(const pdf::SignatureInfo& s)
{
    Verdict v;
    if (!s.checked) {
        v.level = Verdict::Level::Caution;
        v.title = SignTools::tr("確認できません");
        v.details << QString::fromStdString(s.problem);
    } else if (!s.intact) {
        v.title = SignTools::tr("無効：署名したあとに、内容が書き換えられています");
        if (!s.problem.empty())
            v.details << QString::fromStdString(s.problem);
    } else {
        const bool extended = !s.coversAll && !s.allowedChanges;
        v.level = s.trust == Trust::Trusted && !extended ? Verdict::Level::Good : s.trust == Trust::Revoked ? Verdict::Level::Bad : Verdict::Level::Caution;
        v.title = v.level == Verdict::Level::Good ? SignTools::tr("有効")
                : s.trust == Trust::Revoked       ? SignTools::tr("無効：証明書が取り消されています")
                : extended                        ? SignTools::tr("注意：署名のあとに、内容が追加・変更されています")
                                                  : SignTools::tr("内容は変わっていませんが、署名した人を確認できません");
        v.details << (s.coversAll        ? SignTools::tr("署名のあとの変更はありません")
                      : s.allowedChanges ? SignTools::tr("署名のあとに、書き込みや入力などが足されています。署名した内容は変わっていません")
                                         : SignTools::tr("署名した時点の内容は残っていますが、今の表示は、そのときと違うことがあります"));
        v.details << trustText(s);
    }
    if (!s.signer.name.empty())
        v.details << SignTools::tr("証明書の名前：%1").arg(QString::fromStdString(s.signer.name + (s.signer.organization.empty() ? "" : "（" + s.signer.organization + "）")));
    if (!s.signer.issuer.empty())
        v.details << SignTools::tr("発行者：%1").arg(QString::fromStdString(s.signer.issuer));
    if (s.signer.until > 0)
        v.details << SignTools::tr("証明書の期間：%1 〜 %2").arg(day(s.signer.from), day(s.signer.until));
    if (s.timestamp > 0)
        v.details << (s.timestampTrusted ? SignTools::tr("時刻認証局の時刻：%1（%2）") : SignTools::tr("時刻の証明：%1（%2。この時刻認証局が信頼できるかは確認できません）"))
                         .arg(moment(s.timestamp), QString::fromStdString(s.timestampName));
    if (s.time > 0)
        v.details << SignTools::tr("署名した PC の時刻：%1（正しいとは限りません）").arg(moment(s.time));
    if (!s.reason.empty())
        v.details << SignTools::tr("理由：%1").arg(QString::fromStdString(s.reason));
    if (!s.location.empty())
        v.details << SignTools::tr("場所：%1").arg(QString::fromStdString(s.location));
    return v;
}

void showSignatures(const ToolContext& tools)
{
    const QString title = SignTools::tr("電子署名の確認");
    ToolDialog dialog(tools.window, title, {});
    if (tools.tab->isModified())
        dialog.addNote(SignTools::tr("保存していない変更があります。ここでは、開いたときの内容についての結果を表示します。"));
    auto* tree = new QTreeWidget;
    tree->setHeaderHidden(true);
    tree->setWordWrap(true);
    tree->setMinimumSize(620, 340);
    tree->setAccessibleName(title);
    dialog.body()->addWidget(tree, 1);
    std::vector<pdf::SignatureInfo> found;
    const auto refresh = [&] {
        found.clear();
        tree->clear();
        QString error;
        // 保存していない変更の影響を受けないよう、元のファイルを確かめる
        try {
            const std::unique_ptr<pdf::Context> context = tools.context.clone();
            pdf::Document d(*context, toPath(tools.tab->path()), tools.tab->password().toStdString());
            found = pdf::verifySignatures(d, trustedCertificates());
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        for (const pdf::SignatureInfo& s : found) {
            const Verdict v = judge(s);
            const QString mark = v.level == Verdict::Level::Good ? QStringLiteral("✔ ") : v.level == Verdict::Level::Bad ? QStringLiteral("✖ ") : QStringLiteral("⚠ ");
            auto* item = new QTreeWidgetItem(tree, {mark + v.title + (s.page >= 0 ? SignTools::tr("（%1 ページ）").arg(s.page + 1) : QString())});
            QFont bold = tree->font();
            bold.setBold(true);
            item->setFont(0, bold);
            for (const QString& line : v.details)
                new QTreeWidgetItem(item, {line});
            item->setExpanded(true);
        }
        if (found.empty())
            new QTreeWidgetItem(tree, {error.isEmpty() ? SignTools::tr("この PDF には、電子署名がありません") : error});
    };
    auto* trust = dialog.buttons()->addButton(SignTools::tr("この証明書を信頼する…"), QDialogButtonBox::ActionRole);
    auto* forget = dialog.buttons()->addButton(SignTools::tr("信頼をすべて取り消す"), QDialogButtonBox::ActionRole);
    const auto current = [&]() -> const pdf::SignatureInfo* {
        QTreeWidgetItem* item = tree->currentItem();
        if (item && item->parent())
            item = item->parent();
        const int i = item ? tree->indexOfTopLevelItem(item) : found.size() == 1 ? 0 : -1;
        return i >= 0 && i < int(found.size()) ? &found[size_t(i)] : nullptr;
    };
    const auto sync = [&] {
        const pdf::SignatureInfo* s = current();
        trust->setEnabled(s && !s->certificate.empty() && (s->trust == Trust::SelfSigned || s->trust == Trust::UnknownIssuer));
        forget->setEnabled(!trustedCertificates().empty());
    };
    QObject::connect(tree, &QTreeWidget::currentItemChanged, &dialog, sync);
    QObject::connect(trust, &QPushButton::clicked, &dialog, [&] {
        const pdf::SignatureInfo* s = current();
        if (!s || !confirm(&dialog, title, SignTools::tr("「%1」の証明書を信頼しますか？\n\n証明書が本当に本人のものかを、電話など別の方法で確かめてから信頼してください。"
                                                       "\nこの PC の PagiSeal では、これから同じ証明書の署名を「有効」と表示します。").arg(QString::fromStdString(s->signer.name)), SignTools::tr("信頼する")))
            return;
        const QByteArray pem = QByteArray::fromStdString(s->certificate);
        try {
            writeFile(trustFolder() + '/' + QString::fromLatin1(QCryptographicHash::hash(pem, QCryptographicHash::Sha256).toHex().left(32)) + ".pem", pem);
        } catch (const std::exception& e) {
            QMessageBox::warning(&dialog, title, QString::fromUtf8(e.what()));
        }
        refresh();
        sync();
    });
    QObject::connect(forget, &QPushButton::clicked, &dialog, [&] {
        const QDir folder(trustFolder());
        for (const QString& name : folder.entryList({"*.pem"}, QDir::Files))
            QFile::remove(folder.filePath(name));
        refresh();
        sync();
    });
    refresh();
    sync();
    dialog.exec();
}

} // namespace pagiseal::app
