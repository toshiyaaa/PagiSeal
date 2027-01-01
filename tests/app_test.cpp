// 画面の動作のテスト。PAGISEAL_SHOTS にフォルダを指定すると、画面の画像も保存する
#include "app/AboutDialog.h"
#include "app/Reader.h"
#include "app/RecentList.h"
#include "app/MarkPanel.h"
#include "app/DocumentTab.h"
#include "app/DocumentTabs.h"
#include "app/MainWindow.h"
#include "app/PageLayout.h"
#include "app/BatchTools.h"
#include "app/Printing.h"
#include "app/Setup.h"
#include "app/TextFormatBar.h"
#include "app/Theme.h"
#include "app/EditBar.h"
#include "app/FontCatalog.h"
#include "app/EditLayer.h"
#include "app/FormTools.h"
#include "app/TextPicker.h"
#include "app/MarkBar.h"
#include "app/MarkLayer.h"
#include "app/CombineDialog.h"
#include "app/CompareTools.h"
#include "app/ConvertTools.h"
#include "platform/OfficeConverter.h"
#include "app/DocumentTools.h"
#include "app/OcrTools.h"
#include "app/RedactTools.h"
#include "app/SignTools.h"
#include "app/OutlinePanel.h"
#include "app/PageDialogs.h"
#include "app/PageRange.h"
#include "app/ThumbnailPanel.h"
#include "core/pdf/Links.h"
#include "core/pdf/Pages.h"
#include "core/pdf/Redact.h"
#include "core/stamp/FieldLook.h"
#include "app/Recovery.h"
#include "app/SlideShow.h"
#include "app/StampEditor.h"
#include "app/StampLibrary.h"
#include "app/StampPanel.h"
#include "app/ToolStrip.h"
#include "app/ToolbarDialog.h"
#include "platform/SingleInstance.h"
#include "core/stamp/DateText.h"
#include "core/stamp/StampTemplate.h"

#include <QDesktopServices>
#include <QPdfWriter>
#include <QPageSize>
#include <QTextToSpeech>
#include <QTreeWidget>
#include <QTabWidget>
#include <QBuffer>
#include <QTimer>
#include <QMessageBox>
#include <QComboBox>
#include <QPushButton>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QSignalSpy>
#include <QPlainTextEdit>
#include <QImageReader>
#include <QProgressDialog>
#include <QTableWidget>
#include <QClipboard>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPrinter>
#include <QMenuBar>
#include <QAbstractItemView>
#include <QElapsedTimer>
#include <QInputMethodEvent>
#include <QTextCharFormat>
#include <QStatusBar>
#include <QCheckBox>
#include <QScrollBar>
#include <QTabBar>
#include <QToolButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace pagiseal;
using namespace pagiseal::app;

static QString sample(const char* name) { return QStringLiteral(SAMPLE_DIR "/") + name; }

class AppTest : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<pdf::Context> m_context;

    static void shoot(QWidget& window, const QString& name)
    {
        const QString folder = qEnvironmentVariable("PAGISEAL_SHOTS");
        if (!folder.isEmpty())
            QVERIFY(window.grab().save(folder + '/' + name + ".png"));
    }
    static void waitComplete(MainWindow& window)
    {
        QTRY_VERIFY(window.currentTab() && window.currentTab()->isOpen());
        QTRY_VERIFY_WITH_TIMEOUT(window.currentTab()->view()->isComplete(), 10000);
    }

    // 開く指示を受け取り、ほかのアプリは起動しない
    QList<QUrl> m_opened;
    Q_INVOKABLE void rememberUrl(const QUrl& url) { m_opened.append(url); }

private slots:
    void initTestCase()
    {
        QSettings().clear();
        m_context = std::make_unique<pdf::Context>();
        m_context->setJapaneseFontFolder(fontFolder());
        theme::apply(theme::Mode::Light);
        // 予定にないお知らせの画面が出て、テストが止まったままにならないようにする
        auto* watch = new QTimer(this);
        connect(watch, &QTimer::timeout, this, [last = QPointer<QWidget>()]() mutable {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box && last == box) {
                qWarning("予定にない画面: %s", qPrintable(box->text()));
                box->close();
            }
            last = box;
        });
        watch->start(2000);
    }

    // 開いている間も、ほかのアプリがファイルを消したり置き換えたりできる（Windows で大事）
    void fileIsNotLocked()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath(QStringLiteral("見積書 髙橋.pdf"));
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        pdf::Document document(*m_context, toPath(file));
        document.saveAs(toPath(file));
        QVERIFY(QFile::remove(file));
        QVERIFY(document.render(1, 36).width > 0);
    }

    void dates()
    {
        using stamp::formatDateTime;
        const QDateTime when({2026, 12, 13}, {9, 5, 7});
        QCOMPARE(formatDateTime(when, "yyyy.MM.dd HH:mm:ss"), QStringLiteral("2026.12.13 09:05:07"));
        QCOMPARE(formatDateTime(when, QStringLiteral("ggge年M月d日")), QStringLiteral("令和8年12月13日"));
        QCOMPARE(formatDateTime(when, "ge.M.d"), QStringLiteral("R8.12.13"));
        QCOMPARE(formatDateTime(QDate(2019, 5, 1).startOfDay(), QStringLiteral("ggge年")), QStringLiteral("令和元年"));
        QCOMPARE(formatDateTime(QDate(2019, 4, 30).startOfDay(), QStringLiteral("ggge年")), QStringLiteral("平成31年"));
        QCOMPARE(formatDateTime(QDate(1989, 1, 7).startOfDay(), "ge"), QStringLiteral("S64"));
    }

    // 内蔵の印鑑と自動生成の形を一覧の画像にし、画面の見本と PDF の外観が同じことを確かめる
    void stamps()
    {
        using namespace stamp;
        std::vector<StampTemplate> all = builtInStamps();
        for (const QString& name : {QStringLiteral("林"), QStringLiteral("田中"), QStringLiteral("佐々木"), QStringLiteral("長谷川一"), QStringLiteral("勅使河原誠")}) {
            all.push_back(stampFromText(name, Shape::Circle));
            all.push_back(stampFromText(name, Shape::Oval));
        }
        all.push_back(stampFromText(QStringLiteral("株式会社福岡商事之印"), Shape::Square));
        all.push_back(stampFromText(QStringLiteral("博多商店之印"), Shape::Square));
        all.push_back(stampFromText(QStringLiteral("髙橋"), Shape::DateCircle));
        all.push_back(stampFromText(QStringLiteral("サーバー管理"), Shape::Square));
        all.back().worn = 0.7;
        const StampValues values{QDateTime({2026, 12, 13}, {14, 5, 0}), QStringLiteral("山田"), QStringLiteral("総務部"), {}, {}, 1};
        QImage sheet(1500, 1180, QImage::Format_RGB32);
        sheet.fill(Qt::white);
        QPainter painter(&sheet);
        int x = 20, y = 20, tall = 0;
        for (const StampTemplate& s : all) {
            const auto round = StampTemplate::fromJson(s.toJson());
            QVERIFY(round && round->toJson() == s.toJson());
            const Drawing d = render(s, values);
            const double k = 2;
            if (x + d.size.width() * k > 1480) {
                x = 20;
                y += tall + 14;
                tall = 0;
            }
            painter.save();
            painter.translate(x, y);
            painter.scale(k, k);
            d.paint(painter);
            painter.restore();
            x += int(d.size.width() * k) + 16;
            tall = std::max(tall, int(d.size.height() * k));
        }
        painter.end();
        if (!qEnvironmentVariableIsEmpty("PAGISEAL_SHOTS"))
            sheet.save(qEnvironmentVariable("PAGISEAL_SHOTS") + "/stamps.png");

        pdf::Document document(*m_context, toPath(sample("contract.pdf")));
        const pdf::Image plain = document.render(1, 144);
        for (const StampTemplate& s : {all[0], all.back()}) {
            const Drawing d = render(s, values);
            pdf::Mark mark;
            mark.type = pdf::MarkType::Stamp;
            mark.center = {300, 400};
            mark.look = d.appearance();
            pdf::addMark(document, 1, mark);
            const pdf::Image drawn = document.render(1, 144);
            QImage expected(drawn.width, drawn.height, QImage::Format_RGB32);
            expected.fill(Qt::white);
            QPainter p(&expected);
            p.scale(2, 2);
            p.translate(300 - d.size.width() / 2, 400 - d.size.height() / 2);
            d.paint(p);
            p.end();
            int different = 0, ink = 0;
            for (int py = 700; py < 900; ++py)
                for (int px = 500; px < 700; ++px) {
                    const int a = qGreen(expected.pixel(px, py)), b = drawn.rgb[(size_t(py) * drawn.width + px) * 3 + 1];
                    ink += a < 128;
                    different += std::abs(a - b) > 90;
                }
            QVERIFY2(ink > 500 && different < ink / 12, qPrintable(QStringLiteral("%1 / %2").arg(different).arg(ink)));
            document.undo();
            QVERIFY(document.render(1, 144).rgb == plain.rgb);
        }
    }

    void stampImages()
    {
        using namespace stamp;
        // 少し灰色がかった紙に、にじんだ赤い四角
        QImage scan(400, 300, QImage::Format_RGB32);
        scan.fill(QColor(228, 226, 220));
        QPainter p(&scan);
        p.fillRect(100, 80, 120, 90, QColor(200, 40, 40));
        p.end();
        const QImage seal = prepareImage(scan, {});
        QVERIFY(std::abs(seal.width() - 124) <= 2 && std::abs(seal.height() - 94) <= 2);
        QCOMPARE(qAlpha(seal.pixel(60, 40)), 255);
        QCOMPARE(qAlpha(seal.pixel(0, 0)), 0);
        ImageOptions blue;
        blue.recolor = true;
        blue.color = Qt::blue;
        QCOMPARE(prepareImage(scan, blue).pixelColor(60, 40), QColor(Qt::blue));

        StampTemplate s;
        s.shape = Shape::Image;
        s.width = 12.4 / kPointsPerMm * 10;
        s.height = 9.4 / kPointsPerMm * 10;
        s.opacity = 1;
        QBuffer buffer(&s.image);
        buffer.open(QIODevice::WriteOnly);
        seal.save(&buffer, "PNG");
        pdf::Document document(*m_context, toPath(sample("contract.pdf")));
        const pdf::Image before = document.render(0, 72);
        pdf::Mark mark;
        mark.type = pdf::MarkType::Stamp;
        mark.center = {200, 105}; // 見出しの上。透明な部分から、下の文字が見えること
        mark.look = render(s, {}).appearance();
        pdf::addMark(document, 0, mark);
        const pdf::Image after = document.render(0, 72);
        const auto red = [&](int x, int y) { const auto* c = &after.rgb[(size_t(y) * after.width + x) * 3]; return c[0] > 150 && c[1] < 90; };
        QVERIFY(red(200, 105) && red(150, 70));
        QVERIFY(before.rgb != after.rgb);
    }

    void pageRanges()
    {
        using V = std::vector<int>;
        QCOMPARE(*parsePages("1-3, 5", 8), (V{0, 1, 2, 4}));
        QCOMPARE(*parsePages(QStringLiteral("７－、２、３〜２"), 8), (V{6, 7, 1, 2}));
        QCOMPARE(*parsePages("3-1", 8), (V{2, 1, 0}));
        for (const char* bad : {"", "0", "9", "a", "1-9", "-", "1 2"})
            QVERIFY2(!parsePages(bad, 8), bad);
    }

    // 画面の操作で、印鑑を押す・動かす・大きさを変える・元に戻す・保存する
    void stamping()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        StampLibrary::setProfile({QStringLiteral("山田"), QStringLiteral("総務部"), QStringLiteral("見本商事")});
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        MarkLayer* marks = view->marks();
        auto* panel = window.findChild<StampPanel*>();
        QVERIFY(panel);
        window.setMode(MainWindow::Mode::Stamp);
        waitComplete(window);

        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        const auto dragTo = [&](QPoint from, QPoint to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, from);
            QTest::mouseMove(view->viewport(), (from + to) / 2);
            QTest::mouseMove(view->viewport(), to);
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, to);
        };
        panel->choose("builtin-received");
        QCOMPARE(marks->tool(), Tool::Stamp);
        QTest::mouseMove(view->viewport(), at(300, 200));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(300, 200));
        QCOMPARE(marks->tool(), Tool::Select);
        QTRY_VERIFY(marks->selected() && marks->selected()->spec);
        QVERIFY(tab->isModified());
        waitComplete(window);
        shoot(window, "stamping");
        QVERIFY(QString::fromStdString(marks->selected()->info.contents).startsWith(QStringLiteral("受領 20")));

        const auto now = [&] { return *marks->selected()->spec; };
        const QPointF first = now().center;
        dragTo(at(first.x(), first.y()), at(first.x() + 100, first.y() + 60));
        waitComplete(window);
        QVERIFY(std::abs(now().center.x() - first.x() - 100) < 2 && std::abs(now().center.y() - first.y() - 60) < 2);
        const QSizeF size = now().size;
        const QPointF corner = now().center + QPointF(size.width(), size.height()) / 2;
        dragTo(at(corner.x(), corner.y()), at(corner.x() + size.width(), corner.y() + size.height()));
        waitComplete(window);
        QVERIFY(std::abs(now().size.width() - size.width() * 2) < 3);
        QVERIFY(std::abs(now().center.x() - size.width() - (corner.x() - size.width())) < 3); // 左上は動かない

        // 元に戻す（大きさ → 位置 → 押す前）
        tab->worker()->undo();
        QTRY_VERIFY(marks->selected() && std::abs(now().size.width() - size.width()) < 1);
        tab->worker()->undo();
        tab->worker()->undo();
        QTRY_VERIFY(!tab->isModified());
        QTRY_VERIFY(marks->marksOn(0).empty() && !marks->selected());
        for (int i = 0; i < 3; ++i)
            tab->worker()->redo();
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(1));
        QCOMPARE(tab->save(file), QString());
        QVERIFY(!tab->isModified() && !tab->changedOutside());
        {
            const pdf::Document saved(*m_context, toPath(file));
            const auto list = pdf::listMarks(saved, 0);
            QCOMPARE(list.size(), size_t(1));
            QCOMPARE(list[0].author, std::string("山田"));
        }
        // 保存したあとに元に戻しても、変更ありになる
        tab->worker()->undo();
        QTRY_VERIFY(tab->isModified());
        tab->worker()->redo();
        QTRY_VERIFY(!tab->isModified());

        // 割印：2 ページにまたがる
        marks->clearSelection();
        marks->addSeam(*stamp::StampTemplate::fromJson(stamp::stampFromText(QStringLiteral("見本商事之印"), stamp::Shape::Square).toJson()),
                       panel->values({}, {}), {0, 1}, tab->info()->sizes, 0.5);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(2));
        view->goToPage(1);
        waitComplete(window);
        QTRY_COMPARE(marks->marksOn(1).size(), size_t(1));
        tab->worker()->undo();
        QTRY_COMPARE(marks->marksOn(1).size(), size_t(0));

        // 控え：取って、消せること
        {
            Recovery recovery(file);
            QCOMPARE(tab->writeCopy(recovery.workFile()), QString());
            recovery.commit();
            QVERIFY(QFile::exists(recovery.file()));
            QVERIFY(Recovery::leftovers().empty()); // 使用中のものは出てこない
        }
        QVERIFY(Recovery::leftovers().empty());
    }

    void writing()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        MarkLayer* marks = view->marks();
        auto* bar = window.findChild<MarkBar*>();
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        const auto use = [&](Tool tool) { bar->tools()[int(tool)]->trigger(); };
        const auto dragPath = [&](std::vector<QPointF> path) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(path.front().x(), path.front().y()));
            for (const QPointF& p : path)
                QTest::mouseMove(view->viewport(), at(p.x(), p.y()));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(path.back().x(), path.back().y()));
        };
        size_t expected = 0;
        const auto added = [&] {
            ++expected;
            QTRY_COMPARE(marks->marksOn(0).size(), expected);
        };

        use(Tool::Text);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(330, 60));
        auto* editor = view->viewport()->findChild<QPlainTextEdit*>();
        QVERIFY(editor);
        editor->insertPlainText(QStringLiteral("日本語の書き込み\n2 行目 ABC 123"));
        shoot(window, "typing");
        QTest::keyClick(editor, Qt::Key_Escape);
        added();
        QTRY_VERIFY(marks->selected());
        // 置いた場所が、クリックした場所の左上になる
        const stamp::MarkSpec text = *marks->selected()->spec;
        QVERIFY(std::abs(text.center.x() - text.size.width() / 2 - 330) < 2 && std::abs(text.center.y() - text.size.height() / 2 - 60) < 2);
        // ダブルクリックで直す
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, at(text.center.x(), text.center.y()));
        editor = view->viewport()->findChild<QPlainTextEdit*>();
        QVERIFY(editor);
        editor->setPlainText(QStringLiteral("直した文字"));
        QTest::keyClick(editor, Qt::Key_Escape);
        QTRY_VERIFY(QString::fromStdString(marks->marksOn(0)[0].contents) == QStringLiteral("直した文字"));

        use(Tool::Rectangle);
        dragPath({{60, 300}, {120, 330}, {200, 360}});
        added();
        use(Tool::Ellipse);
        dragPath({{220, 300}, {260, 320}, {330, 360}});
        added();
        use(Tool::Arrow);
        dragPath({{350, 360}, {400, 330}, {470, 300}});
        added();
        use(Tool::Ink);
        dragPath({{350, 420}, {370, 400}, {390, 440}, {410, 400}, {430, 440}, {450, 410}});
        added();
        use(Tool::Select);
        // 本文をなぞってハイライト
        use(Tool::Highlight);
        dragPath({{90, 178}, {200, 178}, {300, 178}});
        added();
        QVERIFY(!view->hasSelection());
        QVERIFY(!marks->marksOn(0).back().contents.empty());
        use(Tool::Select);
        // 付箋
        use(Tool::Note);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(40, 120));
        editor = view->viewport()->findChild<QPlainTextEdit*>();
        QVERIFY(editor);
        editor->setPlainText(QStringLiteral("確認をお願いします"));
        QTest::keyClick(editor, Qt::Key_Escape);
        added();
        waitComplete(window);
        shoot(window, "writing");

        // コピーして貼り付け、消す
        view->setFocus();
        QTRY_VERIFY(marks->selected());
        view->copySelection();
        QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
        added();
        QTRY_VERIFY(marks->selected());
        QTest::keyClick(view, Qt::Key_Delete);
        --expected;
        QTRY_COMPARE(marks->marksOn(0).size(), expected);

        // 縦書き
        stamp::MarkSpec vertical;
        vertical.type = pdf::MarkType::Text;
        vertical.text = QStringLiteral("縦書きの、長い文章です。「かっこ」とー（長音）。");
        vertical.style.vertical = true;
        vertical.style.fontSize = 14;
        vertical.center = {520, 500};
        vertical.resize({140, 140});
        marks->add(0, vertical, false);
        added();

        QCOMPARE(tab->save(file), QString());
        pdf::Document saved(*m_context, toPath(file));
        QCOMPARE(pdf::listMarks(saved, 0).size(), expected);
        const pdf::Image image = saved.render(0, 110);
        const QString shots = qEnvironmentVariable("PAGISEAL_SHOTS");
        if (!shots.isEmpty())
            QImage(image.rgb.data(), image.width, image.height, image.width * 3, QImage::Format_RGB888).save(shots + "/written.png");
        // すべて焼き付けても見た目は同じ（付箋だけは消える）
        pdf::flattenMarks(saved, -1);
        QVERIFY(pdf::listMarks(saved, 0).empty());
    }

    void editingContent()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        EditLayer* edit = view->editing();
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        const auto editor = [&] { return edit->input(); };
        std::vector<pdf::TextLine> lines;
        std::string whole;
        const auto read = [&] {
            QCOMPARE(tab->perform([&](pdf::Document& d) { lines = pdf::listLines(d, 0); whole = d.pageText(0); }), QString());
        };
        const auto lineWith = [&](const char* text) {
            for (const pdf::TextLine& l : lines)
                if (l.text.find(text) != std::string::npos)
                    return QPointF((l.area.x0 + l.area.x1) / 2, (l.area.y0 + l.area.y1) / 2);
            return QPointF(-1, -1);
        };
        read();
        auto* bar = window.findChild<EditBar*>();
        bar->contentMode()->trigger();
        QVERIFY(edit->mode() == EditMode::Content && bar->isVisible());
        waitComplete(window);

        // 行をクリックして選び、もう一度クリックして直す
        const QPointF target = lineWith("福岡株式会社");
        QVERIFY(target.x() > 0);
        QTRY_VERIFY(edit->cursorAt(0, target, 1) == Qt::IBeamCursor);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(target.x(), target.y()));
        QVERIFY(edit->selectedLine());
        shoot(window, "edit-selected");
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(target.x(), target.y()));
        QVERIFY(editor());
        QString text = editor()->toPlainText();
        QVERIFY(text.contains(QStringLiteral("福岡株式会社")));
        editor()->setPlainText(text.replace(QStringLiteral("福岡株式会社"), QStringLiteral("博多合同会社")));
        shoot(window, "edit-typing");
        QTest::keyClick(editor(), Qt::Key_Return);
        QVERIFY(!editor());
        read();
        QVERIFY(whole.find("博多合同会社") != std::string::npos && whole.find("福岡株式会社") == std::string::npos);
        waitComplete(window);

        // 途中に足すだけの変更
        QTRY_VERIFY(edit->selectedLine());
        QTest::keyClick(view, Qt::Key_F2);
        QVERIFY(editor());
        text = editor()->toPlainText();
        editor()->setPlainText(text.replace(QStringLiteral("合同会社"), QStringLiteral("第一合同会社")));
        QTest::keyClick(editor(), Qt::Key_Return);
        read();
        QVERIFY(whole.find("博多第一合同会社") != std::string::npos);
        // Esc は変えない
        waitComplete(window);
        QTRY_VERIFY(edit->selectedLine());
        QTest::keyClick(view, Qt::Key_F2);
        editor()->setPlainText(QStringLiteral("やめる"));
        QTest::keyClick(editor(), Qt::Key_Escape);
        read();
        QVERIFY(whole.find("博多第一合同会社") != std::string::npos);

        // 書式
        QTRY_VERIFY(edit->selectedLine());
        edit->restyle({.color = QColor(0xD2, 0x30, 0x1F)});
        read();
        bool red = false;
        for (const auto& l : lines)
            red = red || (l.text.find("博多第一") != std::string::npos && l.color == 0xD2301F);
        QVERIFY(red);

        // 段落
        waitComplete(window);
        edit->setParagraphMode(true);
        const QPointF paragraph = lineWith("延長ケーブル");
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, at(paragraph.x(), paragraph.y()));
        QVERIFY(editor());
        shoot(window, "edit-paragraph");
        QTest::keyClick(editor(), Qt::Key_Escape);
        edit->setParagraphMode(false);

        // 文字を足す
        edit->startAddingText({similarFont(false, false), 18, QColor(0, 0, 255), QFont("BIZ UDGothic")});
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(120, 640));
        QVERIFY(editor());
        editor()->insertPlainText(QStringLiteral("足した文字\n2 行目"));
        QTest::keyClick(editor(), Qt::Key_Return, Qt::ControlModifier);
        read();
        QVERIFY(whole.find("足した文字") != std::string::npos && whole.find("2 行目") != std::string::npos);

        // 画像を足し、動かし、大きさを変え、消す
        QImage picture(60, 30, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        picture.save(&buffer, "PNG");
        tab->worker()->edit([data = std::vector<unsigned char>(png.begin(), png.end())](pdf::Document& d) { pdf::addImage(d, 0, data, fz_make_matrix(120, 0, 0, 60, 300, 600)); });
        std::vector<pdf::PageImage> images;
        const auto readImages = [&] { tab->perform([&](pdf::Document& d) { images = pdf::listImages(d, 0); }); };
        readImages();
        QCOMPARE(images.size(), size_t(1));
        QTRY_VERIFY(edit->cursorAt(0, {360, 630}, 1) == Qt::SizeAllCursor);
        const auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(from.x(), from.y()));
            QTest::mouseMove(view->viewport(), at((from.x() + to.x()) / 2, (from.y() + to.y()) / 2));
            QTest::mouseMove(view->viewport(), at(to.x(), to.y()));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(to.x(), to.y()));
        };
        drag({360, 630}, {400, 600});
        readImages();
        QVERIFY(std::abs(images[0].area.x0 - 340) < 2 && std::abs(images[0].area.y0 - 570) < 2);
        waitComplete(window);
        QTRY_VERIFY(edit->selectedImage() && std::abs(edit->selectedImage()->area.x0 - 340) < 2);
        drag({460, 630}, {520, 660});
        readImages();
        QVERIFY(std::abs(images[0].area.x0 - 340) < 2 && std::abs((images[0].area.x1 - images[0].area.x0) / (images[0].area.y1 - images[0].area.y0) - 2) < 0.1 && images[0].area.x1 > 510);
        waitComplete(window);
        shoot(window, "edit-image");
        QTRY_VERIFY(edit->selectedImage() && edit->selectedImage()->area.x1 > 510);
        QTest::keyClick(view, Qt::Key_Delete);
        readImages();
        QVERIFY(images.empty());

        // 検索と置換
        std::vector<PickedText> found;
        tab->worker()->edit([&](pdf::Document& d) {
            found = findInLines(d, 0, QStringLiteral("以下"), QStringLiteral("これより"), true);
            const QStringList problems = replaceInLines(d, found);
            for (const QString& problem : problems)
                qWarning("%s", qPrintable(problem));
        });
        read();
        QVERIFY(found.size() > 1 && whole.find("以下") == std::string::npos && whole.find("これより") != std::string::npos);

        // リンク
        tab->worker()->edit([](pdf::Document& d) {
            pdf::Link link;
            link.area = {100, 100, 200, 120};
            link.uri = "https://example.com/";
            pdf::addLink(d, 0, link);
            link.area = {100, 130, 200, 150};
            link.page = 0;
            pdf::addLink(d, 0, link);
        });
        std::vector<pdf::Link> links;
        const auto readLinks = [&] { tab->perform([&](pdf::Document& d) { links = d.links(0); }); };
        readLinks();
        QCOMPARE(links.size(), size_t(2));
        QVERIFY(links[0].uri == "https://example.com/" && links[1].page == 0 && std::abs(links[1].area.y0 - 130) < 1);
        tab->worker()->edit([](pdf::Document& d) { pdf::deleteLink(d, 0, 0); });
        readLinks();
        QVERIFY(links.size() == 1 && links[0].page == 0);

        // 書き込みの道具を選ぶと、編集は終わる
        window.findChild<MarkBar*>()->tools()[int(Tool::Rectangle)]->trigger();
        QVERIFY(edit->mode() == EditMode::View && !bar->isVisible());
        QCOMPARE(tab->save(file), QString());
    }

    void redactingInApp()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        {
            pdf::Document d(*m_context, toPath(sample("contract.pdf")));
            pdf::addText(d, {{0, {{"電話 ０９２−１２３−４５６７ taro@example.co.jp 番号 1234-5678-9012 〒812-0011 令和8年1月2日", {60, 700}, 10, 0, 0, 0, false},
                                  {"住所 福岡県福岡市博多区博多駅前1-2-3", {60, 720}, 10, 0, 0, 0, false}}}}, similarFont(false, false), false);
            QStringList all;
            for (const TextPattern& p : textPatterns())
                all << p.expression;
            const auto hits = findPatterns(d, 0, all);
            const auto has = [&](const char* text) { return std::any_of(hits.begin(), hits.end(), [&](const PickedText& h) { return h.match.contains(QString::fromUtf8(text)); }); };
            QVERIFY(has("０９２−１２３−４５６７") && has("taro@example.co.jp") && has("1234-5678-9012") && has("812-0011") && has("令和8年1月2日") && has("福岡県福岡市博多区"));
            QVERIFY(hits[0].areas[0].x1 > hits[0].areas[0].x0);
            d.saveAs(toPath(file));
        }
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        int count = 0;
        for (QAction* a : window.findChildren<QAction*>())
            if (a->text() == QStringLiteral("紙面を囲む"))
                a->trigger();
        QVERIFY(view->editing()->askingArea());
        for (int i = 0; i < 2; ++i) { // 続けて囲める
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(60, 160 + i * 60));
            QTest::mouseMove(view->viewport(), at(200, 180 + i * 60));
            QTest::mouseMove(view->viewport(), at(400, 195 + i * 60));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(400, 195 + i * 60));
        }
        QTest::keyClick(view, Qt::Key_Escape);
        QVERIFY(!view->editing()->askingArea());
        tab->perform([&](pdf::Document& d) { count = pdf::countRedactions(d); });
        QCOMPARE(count, 2);
        waitComplete(window);
        shoot(window, "redact-marked");
        tab->worker()->edit([](pdf::Document& d) { pdf::applyRedactions(d, {}); });
        tab->perform([&](pdf::Document& d) { count = pdf::countRedactions(d); });
        QCOMPARE(count, 0);
        waitComplete(window);
        shoot(window, "redact-done");
        QCOMPARE(tab->save(file), QString());
    }

    void formData()
    {
        const std::vector<QStringList> rows{{QStringLiteral("氏名"), QStringLiteral("備考")}, {QStringLiteral("井上, \"太郎\""), QStringLiteral("1 行目\n2 行目")}};
        QCOMPARE(fromCsv(toCsv(rows)), rows);
        // 日本語版の Excel が書き出す Shift_JIS の CSV：「氏名,数」「髙橋,」（髙は Windows だけの文字）
        QCOMPARE(fromCsv(QByteArray("\x8E\x81\x96\xBC,\x90\x94\r\n\xFB\xFC\x8B\xB4,\r\n")), (std::vector<QStringList>{{QStringLiteral("氏名"), QStringLiteral("数")}, {QStringLiteral("髙橋"), QString()}}));
        const FormValues values{{"a.b", "x<y&z"}, {"氏名", "太郎"}, {"list", "1\n2"}};
        QCOMPARE(fromXfdf(toXfdf(values)), values);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, fromXfdf("<xfdf><fields>"));
    }

    void fillingForm()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("form.pdf");
        {
            pdf::Document d(*m_context, toPath(sample("contract.pdf")));
            const auto add = [&](const char* name, pdf::FieldType type, float x, float y, float w, float h, const std::function<void(pdf::Field&)>& more = {}) {
                pdf::Field f;
                f.name = name;
                f.type = type;
                f.area = {x, y, x + w, y + h};
                if (more)
                    more(f);
                return pdf::addField(d, 0, f, stamp::paintField);
            };
            add("氏名", pdf::FieldType::Text, 80, 560, 160, 20);
            add("備考", pdf::FieldType::Text, 80, 590, 200, 50, [](pdf::Field& f) { f.multiline = true; });
            add("番号", pdf::FieldType::Text, 80, 650, 140, 20, [](pdf::Field& f) { f.comb = true; f.maxLength = 7; });
            add("金額", pdf::FieldType::Text, 80, 680, 120, 20, [](pdf::Field& f) { f.align = 2; f.format = "AFNumber_Format(0, 0, 0, 0, \"\", true);"; });
            add("同意", pdf::FieldType::Check, 320, 560, 16, 16);
            add("区分", pdf::FieldType::Radio, 320, 590, 16, 16);
            add("区分", pdf::FieldType::Radio, 350, 590, 16, 16);
            add("都市", pdf::FieldType::Combo, 320, 620, 120, 20, [](pdf::Field& f) { f.options = {{"t", "東京"}, {"f", "福岡"}}; f.editable = true; });
            add("品目", pdf::FieldType::List, 320, 650, 120, 50, [](pdf::Field& f) { f.options = {{"1", "ケーブル"}, {"2", "電源"}}; });
            d.saveAs(toPath(file));
        }
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        EditLayer* edit = view->editing();
        view->goToPage(0, 400);
        waitComplete(window);
        QTRY_COMPARE(edit->fieldsOn(0).size(), size_t(9));
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        const auto value = [&](const char* name) {
            tab->perform([](pdf::Document&) {});
            std::string result;
            tab->perform([&](pdf::Document& d) {
                for (const pdf::Field& f : pdf::listFields(d, 0))
                    if (f.name == name && (f.type != pdf::FieldType::Radio || f.checked))
                        result = f.value;
            });
            return QString::fromStdString(result);
        };
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(120, 570));
        QVERIFY(edit->input());
        edit->input()->insertPlainText(QStringLiteral("井上 太郎"));
        QTest::keyClick(edit->input(), Qt::Key_Tab); // 次の欄へ
        QVERIFY(edit->input());
        edit->input()->insertPlainText(QStringLiteral("長い備考は、欄の幅に合わせて折り返します。長い備考は、欄の幅に合わせて折り返します。"));
        QTest::keyClick(edit->input(), Qt::Key_Tab);
        edit->input()->insertPlainText(QStringLiteral("8120011"));
        QTest::keyClick(edit->input(), Qt::Key_Return);
        QVERIFY(!edit->input());
        QCOMPARE(value("氏名"), QStringLiteral("井上 太郎"));
        QCOMPARE(value("番号"), QStringLiteral("8120011"));
        QTRY_VERIFY(edit->fieldsOn(0)[0].value == "井上 太郎");
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(328, 568));
        QCOMPARE(value("同意"), QStringLiteral("Yes"));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(358, 598));
        QCOMPARE(value("区分"), QStringLiteral("2"));
        tab->worker()->edit([](pdf::Document& d) { pdf::fillForm(d, {{"金額", "1234567"}, {"都市", "f"}, {"品目", "2"}}, stamp::paintField); });
        tab->perform([](pdf::Document&) {});
        waitComplete(window);
        shoot(window, "form-filled");

        // 作成
        window.findChild<EditBar*>()->formMode()->trigger();
        waitComplete(window);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(120, 570));
        QVERIFY(edit->selectedField() && edit->selectedField()->name == "氏名");
        shoot(window, "form-design");
        QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
        tab->perform([](pdf::Document&) {});
        QTRY_VERIFY(edit->selectedField() && std::abs(edit->selectedField()->area.x0 - 90) < 1);
        QCOMPARE(value("氏名"), QStringLiteral("井上 太郎"));
        QTest::keyClick(view, Qt::Key_Delete);
        tab->perform([](pdf::Document&) {});
        QTRY_COMPARE(edit->fieldsOn(0).size(), size_t(8));
        // 順番
        std::vector<int> ids;
        for (const pdf::Field& f : edit->fieldsOn(0))
            ids.insert(ids.begin(), f.id);
        tab->worker()->edit([ids](pdf::Document& d) { pdf::orderFields(d, 0, ids); });
        std::vector<int> after;
        tab->perform([&](pdf::Document& d) {
            for (const pdf::Field& f : pdf::listFields(d, 0))
                after.push_back(f.id);
        });
        QCOMPARE(after, ids);
        QCOMPARE(tab->save(file), QString());
    }

private:
    // 次に開く設定の画面を受け取り、画像にしてから act を行う
    static void whenDialog(const QString& shot, const std::function<void(QDialog*)>& act)
    {
        auto* timer = new QTimer(qApp);
        connect(timer, &QTimer::timeout, qApp, [=] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isVisible() || qobject_cast<QProgressDialog*>(dialog))
                return;
            timer->stop();
            timer->deleteLater();
            QTest::qWait(150);
            if (!shot.isEmpty())
                shoot(*dialog, shot);
            act(dialog);
        });
        timer->start(50);
    }

    ToolContext toolsFor(MainWindow& window, StampLibrary& stamps, QString* opened)
    {
        return {*m_context, &window, window.currentTab(), &stamps, [opened](const QString& f) { *opened = f; }};
    }

private slots:
    void signing()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf"), signedFile = folder.filePath("signed.pdf"), altered = folder.filePath("altered.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        stamp::StampValues values{QDateTime::currentDateTime(), QStringLiteral("井上"), {}, {}, {}, 1};
        const auto seal = stamp::stampFromText(QStringLiteral("井上"), stamp::Shape::Circle);
        const stamp::Drawing look = signatureLook({200, 60}, seal, values, {QStringLiteral("井上 太郎"), "2026/12/13 10:00:00", QStringLiteral("内容を承認しました")});
        QVERIFY(look.shapes.size() > 3);
        for (const auto& s : look.shapes)
            QVERIFY(QRectF(-1, -1, 202, 62).contains(s.path.boundingRect()));
        {
            pdf::Document d(*m_context, toPath(file));
            pdf::SignRequest r;
            r.area = {320, 600, 520, 660};
            r.look = look.appearance();
            r.name = "井上 太郎";
            r.reason = "内容を承認しました";
            r.password = "password1";
            r.identity = pdf::createIdentity("井上 太郎", "", "", r.password, 2);
            pdf::signDocument(d, toPath(signedFile), r);
            pdf::Document again(*m_context, toPath(signedFile));
            const auto found = pdf::verifySignatures(again, {});
            QCOMPARE(found.size(), size_t(1));
            QVERIFY(judge(found[0]).level == Verdict::Level::Caution);
            QVERIFY(judge(pdf::verifySignatures(again, {found[0].certificate})[0]).level == Verdict::Level::Good);
            QByteArray data = readFile(signedFile);
            const qsizetype at = data.indexOf("/Producer");
            QVERIFY(at > 0);
            data[at + 12] = char(data[at + 12] ^ 1);
            writeFile(altered, data);
            pdf::Document broken(*m_context, toPath(altered));
            QVERIFY(judge(pdf::verifySignatures(broken, {found[0].certificate})[0]).level == Verdict::Level::Bad);
        }
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(signedFile);
        waitComplete(window);
        window.currentTab()->view()->goToPage(0, 400);
        waitComplete(window);
        shoot(window, "signed");
        StampLibrary stamps;
        QString opened;
        const ToolContext tools = toolsFor(window, stamps, &opened);
        whenDialog("sign-check", [](QDialog* d) { d->reject(); });
        showSignatures(tools);
        whenDialog("sign-dialog", [](QDialog* d) { d->reject(); });
        signPdf(tools);
        whenDialog("sign-create", [](QDialog* d) { d->reject(); });
        createCertificate(tools);
    }

    void measuringAndReplying()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        MarkLayer* marks = view->marks();
        auto* bar = window.findChild<MarkBar*>();
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        const auto use = [&](Tool tool) { bar->tools()[int(tool)]->trigger(); };
        const auto click = [&](double x, double y) {
            QTest::mouseMove(view->viewport(), at(x, y));
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(x, y));
        };
        const auto dragTo = [&](QPointF a, QPointF b) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(a.x(), a.y()));
            QTest::mouseMove(view->viewport(), at((a.x() + b.x()) / 2, (a.y() + b.y()) / 2));
            QTest::mouseMove(view->viewport(), at(b.x(), b.y()));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(b.x(), b.y()));
        };
        // 吹き出し：指す場所から引いて、文字を書く
        use(Tool::Callout);
        dragTo({120, 330}, {220, 290});
        auto* editor = view->viewport()->findChild<QPlainTextEdit*>();
        QVERIFY(editor);
        editor->insertPlainText(QStringLiteral("ここを直してください"));
        QTest::keyClick(editor, Qt::Key_Escape);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(1));
        QTRY_VERIFY(marks->selected());
        QVERIFY(marks->selected()->spec->isCallout());
        // 文字を動かしても、指す場所は変わらない
        const QPointF tip = marks->selected()->spec->strokes[0][0], middle = marks->selected()->spec->center;
        dragTo(middle, middle + QPointF(60, 10));
        QTRY_VERIFY(std::abs(marks->selected()->spec->center.x() - middle.x() - 60) < 2);
        QCOMPARE(marks->selected()->spec->strokes[0][0], tip);
        // 線の先だけを動かす
        dragTo(tip, tip + QPointF(-30, 20));
        QTRY_VERIFY(std::abs(marks->selected()->spec->strokes[0][0].x() - tip.x() + 30) < 2);
        QVERIFY(std::abs(marks->selected()->spec->center.x() - middle.x() - 60) < 2);

        use(Tool::Polygon);
        for (const QPointF p : {QPointF(80, 420), QPointF(160, 400), QPointF(190, 460)})
            click(p.x(), p.y());
        QVERIFY(marks->isDrawingPath());
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(2));
        QCOMPARE(marks->marksOn(0)[1].type, pdf::MarkType::Polygon);
        use(Tool::PolyLine);
        click(220, 460);
        click(260, 410);
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, at(260, 410));
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(3));
        QCOMPARE(marks->marksOn(0)[2].type, pdf::MarkType::PolyLine);
        // 途中でやめると、何も残らない
        use(Tool::Polygon);
        click(300, 500);
        QTest::keyClick(view, Qt::Key_Escape);
        QVERIFY(!marks->isDrawingPath());

        // 72 pt = 25.4 mm
        QSettings().setValue("measure/scale", 100);
        QSettings().setValue("measure/unit", "m");
        use(Tool::Distance);
        dragTo({320, 420}, {464, 420});
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(4));
        const QString measured = QString::fromStdString(marks->marksOn(0)[3].contents);
        QVERIFY2(measured.endsWith(" m") && std::abs(measured.split(' ')[0].toDouble() - 5.08) < 0.06, qPrintable(measured));
        use(Tool::Area);
        for (const QPointF p : {QPointF(320, 470), QPointF(464, 470), QPointF(464, 542), QPointF(320, 542)})
            click(p.x(), p.y());
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(5));
        const QString area = QString::fromStdString(marks->marksOn(0)[4].contents);
        QVERIFY2(area.endsWith(QStringLiteral(" m²")) && std::abs(area.split(' ')[0].toDouble() - 12.9) < 0.3, qPrintable(area));

        // 返信と一覧
        auto* panel = window.findChild<MarkPanel*>();
        for (QWidget* w = panel; w; w = w->parentWidget())
            if (auto* tabs = qobject_cast<QTabWidget*>(w))
                tabs->setCurrentWidget(panel);
        QTRY_COMPARE(panel->list()->topLevelItemCount(), 1);
        QTRY_COMPARE(panel->list()->topLevelItem(0)->childCount(), 5);
        whenDialog("reply", [](QDialog* d) {
            d->findChild<QPlainTextEdit*>()->setPlainText(QStringLiteral("直しました"));
            d->accept();
        });
        emit view->replyRequested(0, marks->marksOn(0)[0]);
        QTRY_COMPARE(panel->list()->topLevelItem(0)->child(0)->childCount(), 1);
        QCOMPARE(marks->marksOn(0).size(), size_t(5));
        waitComplete(window);
        shoot(window, "measuring");
        auto* text = panel->findChild<QLineEdit*>();
        text->setText(QStringLiteral("直して"));
        QCOMPARE(panel->list()->topLevelItem(0)->childCount(), 1);
        text->clear();
        // 返信ごとまとめて消し、元に戻す
        std::vector<std::pair<int, int>> all;
        for (const pdf::MarkInfo& m : marks->marksOn(0))
            all.emplace_back(0, m.id);
        whenDialog({}, [](QDialog* d) {
            for (auto* b : d->findChildren<QPushButton*>())
                if (b->text() == QStringLiteral("消す"))
                    b->click();
        });
        emit panel->deleteRequested(all);
        QTRY_VERIFY(marks->marksOn(0).empty());
        tab->worker()->undo();
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(5));
        QCOMPARE(tab->save(file), QString());
        pdf::Document saved(*m_context, toPath(file));
        QCOMPARE(pdf::listMarks(saved, 0).size(), size_t(6));
    }

    void converting()
    {
        QTemporaryDir folder;
        pdf::Document d(*m_context, toPath(sample("contract.pdf")));
        QCOMPARE(writeImages(d, {0, 1}, ImageFormat::Png, 100, folder.filePath("p.png"), {}).size(), 2);
        QVERIFY(std::abs(QImage(folder.filePath("p_1.png")).width() - 827) <= 1);
        QCOMPARE(writeImages(d, {0}, ImageFormat::Jpeg, 100, folder.filePath("one.jpg"), {}), QStringList{folder.filePath("one.jpg")});
        writeImages(d, {0, 1}, ImageFormat::Tiff, 100, folder.filePath("all.tiff"), {});
        // 作った TIFF を読み戻すと、同じ絵が 2 枚ある
        pdf::Document back(*m_context);
        const QByteArray tiff = readFile(folder.filePath("all.tiff"));
        pdf::insertImagePage(back, 0, toBytes(tiff), {});
        const pdf::Image a = d.render(0, 100), b = back.render(0, 100);
        QVERIFY(std::abs(a.width - b.width) <= 1);
        QImageReader reader(folder.filePath("all.tiff"));
        if (reader.canRead()) {
            QCOMPARE(reader.imageCount(), 2);
            const QImage first = reader.read().convertToFormat(QImage::Format_RGB888);
            QVERIFY(first == QImage(a.rgb.data(), a.width, a.height, a.width * 3, QImage::Format_RGB888));
        }
    }

    // Microsoft Office での変換。入っていないソフトの分は飛ばす
    void officeConversion()
    {
        QCOMPARE(officeFor("a.DOCX"), OfficeApp::Word);
        QCOMPARE(officeFor("a.csv"), OfficeApp::Excel);
        QCOMPARE(officeFor("a.ppt"), OfficeApp::PowerPoint);
        QCOMPARE(officeFor("a.png"), OfficeApp::None);
        const auto onlyWord = [](OfficeApp app) { return app == OfficeApp::Word; };
        QCOMPARE(missingOffice({"a.docx", "b.txt"}, onlyWord), QStringList());
        QCOMPARE(missingOffice({"a.docx", "b.xlsx", "c.xls", "d.pptx"}, onlyWord), (QStringList{"Microsoft Excel", "Microsoft PowerPoint"}));

        QTemporaryDir folder;
        pdf::Document d(*m_context, toPath(sample("contract.pdf")));
        const std::pair<const char*, pdf::ConvertFormat> made[] = {{"契約 [控え].docx", pdf::ConvertFormat::Word}, {"契約 [控え].xlsx", pdf::ConvertFormat::Excel}, {"契約 [控え].pptx", pdf::ConvertFormat::PowerPoint}};
        QStringList files;
        for (const auto& [name, format] : made) {
            files << folder.filePath(name);
            pdf::convertDocument(d, {0, 1}, format, toPath(files.back()), {});
        }
        files << folder.filePath("utf8.txt") << folder.filePath("sjis.txt") << folder.filePath("表.csv");
        writeFile(files[3], QStringLiteral("会議用マイク 髙﨑").toUtf8());
        writeFile(files[4], QByteArray("\x89\xEF\x8B\x63\x97\x70\x83\x7D\x83\x43\x83\x4E")); // シフト JIS の「会議用マイク」
        writeFile(files[5], QStringLiteral("品名,数量\n会議用マイク,2\n").toUtf8());
        auto office = std::make_unique<OfficeBatch>();
        for (const QString& file : files) {
            if (!isInstalled(officeFor(file)))
                continue;
            const QByteArray before = readFile(file);
            const QString output = file + ".pdf";
            QElapsedTimer clock;
            clock.start();
            try {
                QVERIFY(office->convert(file, output));
            } catch (const std::exception& e) {
                QFAIL(e.what());
            }
            qInfo("%s %lld ms", qPrintable(QFileInfo(file).fileName()), clock.elapsed());
            const pdf::Document back(*m_context, toPath(output));
            std::string text;
            for (int p = 0; p < back.pageCount(); ++p)
                text += back.pageText(p);
            QVERIFY2(text.find("会議用マイク") != std::string::npos, text.c_str());
            QCOMPARE(readFile(file), before); // 元のファイルは変わらない
            if (const QString shots = qEnvironmentVariable("PAGISEAL_SHOTS"); !shots.isEmpty())
                writeImages(back, {0}, ImageFormat::Png, 60, shots + "/office-" + QFileInfo(file).suffix() + ".png", {});
        }
        // 途中でやめる。壊れたファイルは、理由を出す
        if (isInstalled(OfficeApp::Word)) {
            {
                QElapsedTimer clock;
                clock.start();
                OfficeBatch stopping([&] { return clock.elapsed() > 700; });
                QVERIFY(!stopping.convert(files[0], folder.filePath("stopped.pdf")) || clock.elapsed() < 800);
                QVERIFY(clock.elapsed() < 2000);
            }
            writeFile(folder.filePath("broken.docx"), "PK broken");
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, office->convert(folder.filePath("broken.docx"), folder.filePath("broken.pdf")));
            QVERIFY(office->convert(files[0], folder.filePath("after.pdf"))); // 失敗のあとも続けられる
        }
    }

    void toolDialogs()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf"), scan = folder.filePath("scan.pdf");
        {
            pdf::Document d(*m_context, toPath(sample("contract.pdf")));
            const auto found = findInLines(d, 0, QStringLiteral("30000"), QStringLiteral("33000"), true);
            QCOMPARE(replaceInLines(d, found), QStringList());
            pdf::drawOnPage(d, 1, [] {
                stamp::MarkSpec s;
                s.type = pdf::MarkType::Rectangle;
                s.center = {300, 400};
                s.size = {100, 60};
                return s.build();
            }(), false);
            d.saveAs(toPath(file));
            const pdf::Image image = d.render(0, 200);
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            QImage(image.rgb.data(), image.width, image.height, image.width * 3, QImage::Format_RGB888).save(&buffer, "PNG");
            pdf::Document s(*m_context);
            pdf::insertImagePage(s, 0, toBytes(png), {595, 842});
            s.saveAs(toPath(scan));
        }
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        StampLibrary stamps;
        QString opened;
        ToolContext tools = toolsFor(window, stamps, &opened);
        bool seen = false;
        whenDialog("compare", [&seen](QDialog* d) {
            auto* list = d->findChild<QListWidget*>();
            seen = list && list->count() == 2;
            d->reject();
        });
        compareFiles(tools, sample("contract.pdf"), file, "contract.pdf", "doc.pdf", {}, {});
        QVERIFY(seen);
        const std::pair<const char*, void (*)(const ToolContext&)> dialogs[] = {
            {"convert", convertPdf}, {"attachments", showAttachments}, {"resize", resizeSheets}, {"folder-search", searchFolder}, {"ocr", recognizeText},
            {"replace", replaceAllText}, {"redact-search", markTextForRedaction}, {"hidden", cleanHidden}, {"detect", detectFields}};
        for (const auto& [name, run] : dialogs) {
            bool shown = false;
            whenDialog(QStringLiteral("tool-") + name, [&shown](QDialog* d) { shown = true; d->reject(); });
            run(tools);
            QVERIFY2(shown, name);
        }
        for (const auto type : {pdf::FieldType::Text, pdf::FieldType::Combo}) {
            pdf::Field f;
            f.type = type;
            f.name = "欄";
            whenDialog(QStringLiteral("field-%1").arg(int(type)), [](QDialog* d) { d->reject(); });
            editField(tools, 0, f);
        }

        // 文字認識：確認の画面で直した文字が、PDF に入る
        window.openFile(scan);
        waitComplete(window);
        tools.tab = window.currentTab();
        std::map<int, pdf::OcrPage> result;
        pdf::OcrOptions options;
        options.data = ocrDataFolder();
        QVERIFY(!options.data.empty());
        options.hand = handReader();
        QVERIFY(options.hand != nullptr);
        QCOMPARE(tools.tab->perform([&](pdf::Document& d) { result[0] = pdf::recognize(d, 0, options); }), QString());
        whenDialog("ocr-review", [](QDialog* d) {
            auto* table = d->findChild<QTableWidget*>();
            table->item(0, 1)->setText(QStringLiteral("直した題名"));
            d->accept();
        });
        QVERIFY(reviewText(tools, result));
        tools.tab->worker()->edit([result](pdf::Document& d) { pdf::addRecognizedText(d, result, similarFont(false, false)); });
        std::string text;
        tools.tab->perform([&](pdf::Document& d) { text = d.pageText(0); });
        QVERIFY(text.find("直した題名") != std::string::npos && text.find("延長ケーブル") != std::string::npos);
    }

    // 1 回の edit の中で失敗したら、途中までの変更も残らない
    void failedEdit()
    {
        DocumentWorker worker(*m_context, sample("contract.pdf"));
        QSignalSpy opened(&worker, &DocumentWorker::opened), failed(&worker, &DocumentWorker::editFailed), texts(&worker, &DocumentWorker::textReady);
        worker.open();
        QTRY_COMPARE(opened.count(), 1);
        stamp::MarkSpec spec;
        spec.type = pdf::MarkType::Rectangle;
        spec.center = {100, 100};
        spec.size = {50, 50};
        const pdf::Mark mark = spec.build();
        worker.edit([mark](pdf::Document& d) {
            pdf::addMark(d, 0, mark);
            pdf::moveMark(d, 0, 999999, 1, 1);
        });
        QTRY_COMPARE(failed.count(), 1);
        worker.setWantedText({0});
        QTRY_COMPARE(texts.count(), 1);
        QVERIFY(texts[0][1].value<std::shared_ptr<const PageText>>()->marks.empty());
        worker.addMark(0, mark);
        QSignalSpy state(&worker, &DocumentWorker::stateChanged);
        QTRY_VERIFY(!state.isEmpty() && state.last()[0].value<EditState>().canUndo);
    }

    void arrangingPages()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        const auto count = [&] { return tab->view()->pageCount(); };
        const auto act = [&](const QString& text) {
            for (QAction* a : window.findChildren<QAction*>())
                if (a->text() == text)
                    return a->trigger();
            QFAIL(qPrintable(text));
        };
        act(QStringLiteral("白紙を入れる")); // 1 ページ目の後ろ
        QTRY_COMPARE(count(), 3);
        waitComplete(window);
        const std::vector<int> ids = tab->info()->pageIds;
        tab->thumbnails()->selectPages({0, 1});
        emit tab->thumbnails()->pagesMoved({0, 1}, 3);
        QTRY_COMPARE(tab->info()->pageIds, (std::vector<int>{ids[2], ids[0], ids[1]}));
        QCOMPARE(tab->thumbnails()->selectedPages(), (std::vector<int>{1, 2})); // 動かしたページを選んだまま
        waitComplete(window);
        QTRY_VERIFY(tab->thumbnails()->missing().empty());
        shoot(window, "arranged");
        act(QStringLiteral("右に 90° 回す"));
        QTRY_VERIFY(tab->info()->sizes[1].width > tab->info()->sizes[1].height);
        emit tab->thumbnails()->deleteRequested();
        QTRY_COMPARE(count(), 1);
        QTimer::singleShot(100, [] { QApplication::activeModalWidget()->close(); }); // 最後の 1 ページは消せない（お知らせが出る）
        emit tab->thumbnails()->deleteRequested();
        QCOMPARE(count(), 1);
        for (int i = 0; i < 4; ++i)
            tab->worker()->undo();
        QTRY_COMPARE(count(), 2);
        QTRY_VERIFY(!tab->isModified());

        // しおり
        tab->view()->goToPage(1);
        tab->outline()->addHere();
        auto* edit = tab->outline()->findChild<QLineEdit*>();
        QVERIFY(edit);
        edit->setText(QStringLiteral("二章"));
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE(tab->info()->outline.size(), size_t(2)); // 見本には、はじめから 1 つある
        QCOMPARE(QString::fromStdString(tab->info()->outline[1].title), QStringLiteral("二章"));
        QCOMPARE(tab->info()->outline[1].page, 1);

        // 結合
        CombineDialog combine(*m_context);
        QImage photo(400, 300, QImage::Format_RGB32);
        photo.fill(Qt::darkGreen);
        QVERIFY(photo.save(folder.filePath("photo.bmp")));
        combine.addFiles({sample("contract.pdf"), folder.filePath("photo.bmp"), sample("contract-gothic.pdf")});
        combine.show();
        shoot(combine, "combine");
        const QString joined = folder.filePath("joined.pdf");
        QVERIFY(combine.combine(joined));
        const pdf::Document result(*m_context, toPath(joined));
        QCOMPARE(result.pageCount(), 2 + 1 + pdf::Document(*m_context, toPath(sample("contract-gothic.pdf"))).pageCount());
        QCOMPARE(result.outline().size(), size_t(5)); // ファイル名の 3 つと、元からあった 2 つ
        QCOMPARE(result.outline()[2].page, 2);
        QVERIFY(std::abs(result.pageSizes()[2].width - 842) < 1); // 横長の画像は、A4 横になる
    }

    // 設定の画面を出して、見本を画像にする。内容は「入れる」を押した結果で確かめる
    void pageDialogs()
    {
        pdf::Document document(*m_context, toPath(sample("contract.pdf")));
        const pdf::Image raw = document.render(0, 40);
        const PageSample s{QImage(raw.rgb.data(), raw.width, raw.height, raw.width * 3, QImage::Format_RGB888).copy(), document.pageSizes()[0], 0, 2,
                           QStringLiteral("契約書"), "1-2"};
        const auto answer = [](const QString& name, std::function<void(QDialog*)> prepare = {}) {
            QTimer::singleShot(100, [name, prepare] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                if (prepare)
                    prepare(dialog);
                shoot(*dialog, name);
                dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            });
        };
        answer("dialog-numbers", [](QDialog* d) { d->findChild<QComboBox*>()->setEditText("{page} / {pages}"); });
        const auto numbers = askPageNumbers(nullptr, s);
        QVERIFY(numbers && numbers->pages.size() == 2);
        const auto second = numbers->make(1, s.size);
        QVERIFY(second);
        QCOMPARE(second->text, QStringLiteral("2 / 2"));
        QVERIFY(second->center.y() > s.size.height - 60);
        answer("dialog-watermark");
        const auto watermark = askWatermark(nullptr, s);
        QVERIFY(watermark && watermark->make(0, s.size));
        // 縦書きにすると、上から下に並ぶ
        const auto down = [](QDialog* d) {
            auto* writing = d->findChild<WritingSwitch*>();
            QVERIFY(writing && !writing->isVertical());
            writing->findChildren<QToolButton*>().last()->click();
            QVERIFY(writing->isVertical());
            QCoreApplication::processEvents();
        };
        answer("dialog-watermark-down", down);
        const auto tallMark = askWatermark(nullptr, s);
        QVERIFY(tallMark && tallMark->make(0, s.size)->style.vertical);
        answer("dialog-numbers-down", [down](QDialog* d) {
            d->findChild<QComboBox*>()->setEditText(QStringLiteral("第 {page} 頁"));
            down(d);
        });
        const auto tallNumber = askPageNumbers(nullptr, s);
        QVERIFY(tallNumber && tallNumber->make(0, s.size)->size.height() > tallNumber->make(0, s.size)->size.width());
        answer("dialog-crop", [](QDialog* d) {
            for (QPushButton* b : d->findChildren<QPushButton*>())
                if (b->text() == QStringLiteral("余白を自動で測る"))
                    b->click();
        });
        const auto crop = askCrop(nullptr, s);
        QVERIFY(crop && crop->margins.bottom > 200 && crop->margins.left > 20);
        answer("dialog-split");
        const auto split = askSplit(nullptr, s, {}, "/tmp");
        QVERIFY(split && split->parts.size() == 2);
        answer("dialog-properties");
        QVERIFY(askProperties(nullptr, pdf::properties(document)));

        pdf::drawOnPage(document, 0, watermark->make(0, s.size)->build(), false);
        pdf::drawOnPage(document, 0, numbers->make(0, s.size)->build(), false);
        QVERIFY(document.render(0, 40).rgb != raw.rgb);
    }

    void stampLibrary()
    {
        QTemporaryDir folder;
        StampLibrary library;
        for (const auto& s : std::vector(library.own()))
            library.remove(s.id);
        library.save(stamp::stampFromText(QStringLiteral("田中"), stamp::Shape::Circle));
        QCOMPARE(library.own().size(), size_t(1));
        library.exportTo(folder.filePath("a.pagistamp"), library.own());
        QCOMPARE(library.importFrom(folder.filePath("a.pagistamp")), 1);
        QCOMPARE(StampLibrary().own().size(), size_t(2));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.importFrom(sample("contract.pdf")));
        for (const auto& s : std::vector(library.own()))
            library.remove(s.id);
        QVERIFY(library.own().empty());

        StampEditor editor(*library.find("builtin-received"), {QDateTime::currentDateTime(), QStringLiteral("山田"), {}, {}, {}, 1});
        editor.show();
        shoot(editor, "stamp-editor");
        StampEditor images({}, {});
        QImage scan(300, 300, QImage::Format_RGB32);
        scan.fill(QColor(240, 238, 230));
        QPainter p(&scan);
        p.setPen(QPen(QColor(205, 45, 40), 12));
        p.drawEllipse(60, 60, 180, 180);
        p.drawLine(150, 90, 150, 210);
        p.end();
        QVERIFY(scan.save(folder.filePath("seal.png")));
        QVERIFY(images.loadImage(folder.filePath("seal.png")));
        images.show();
        shoot(images, "stamp-image");
        QVERIFY(std::abs(images.stamp().width - 20) < 0.1 && std::abs(images.stamp().height - 20) < 0.5);
    }

    void layout()
    {
        const std::vector<pdf::PageSize> sizes(5, {100, 200});
        PageLayout l;
        l.update(sizes, {}, 2, 1000, 10);
        QCOMPARE(l.page(0), QRect(400, 10, 200, 400));
        QCOMPARE(l.page(1).top(), 420);
        QCOMPARE(l.size(), QSize(1000, 10 + 5 * 410));
        QCOMPARE(l.pagesBetween(0, 415), std::make_pair(0, 0));
        QCOMPARE(l.pagesBetween(405, 425), std::make_pair(0, 1));
        QCOMPARE(l.pageAt(99999), 4);

        // 右とじの見開き。表紙は左側、その次は右が先のページ
        l.update(sizes, {Spread::FacingWithCover, true, 0}, 1, 1000, 10);
        QCOMPARE(l.page(0).right() + 1, 500);
        QCOMPARE(l.page(1).left(), 500);
        QCOMPARE(l.page(2).right() + 1, 500);
        QCOMPARE(l.page(1).top(), l.page(2).top());
        l.update(sizes, {Spread::Facing, false, 0}, 1, 1000, 10);
        QCOMPARE(l.page(0).right() + 1, l.page(1).left());
        QCOMPARE(l.page(4).right() + 1, 500);

        // 回した表示でも、ページの四隅が正しい角に来る
        for (const int rotation : {0, 90, 180, 270}) {
            l.update(sizes, {Spread::Single, false, rotation}, 1, 1000, 10);
            const QRectF r = l.fromPage(1).mapRect(QRectF(0, 0, 100, 200));
            QCOMPARE(r, QRectF(l.page(1)));
            const QPointF corner = l.fromPage(1).map(QPointF(0, 0));
            const QRectF p(l.page(1));
            QCOMPARE(corner, rotation == 0 ? p.topLeft() : rotation == 90 ? p.topRight() : rotation == 180 ? p.bottomRight() : p.bottomLeft());
        }
        QCOMPARE(PageLayout::fitScale(sizes, {}, 0, {220, 100}, 10, false), 2.0);
        QCOMPARE(PageLayout::fitScale(sizes, {}, 0, {220, 120}, 10, true), 0.5);
    }

    void recentList()
    {
        const QDateTime now({2026, 12, 14}, {14, 5});
        QCOMPARE(RecentList::timeText(now.addSecs(-3600), now), QStringLiteral("今日 13:05"));
        QCOMPARE(RecentList::timeText(QDateTime({2026, 12, 13}, {23, 59}), now), QStringLiteral("昨日 23:59"));
        QCOMPARE(RecentList::timeText(QDateTime({2026, 12, 10}, {9, 3}), now), QStringLiteral("12月10日（木） 9:03"));
        QCOMPARE(RecentList::timeText(QDateTime({2025, 12, 31}, {9, 3}), now), QStringLiteral("2025年12月31日 9:03"));
        QCOMPARE(RecentList::timeText({}, now), QStringLiteral("記録なし"));
        const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
        QCOMPARE(RecentList::placeText(desktop + "/a.pdf"), QStringLiteral("デスクトップ"));
        QCOMPARE(RecentList::placeText(desktop + QStringLiteral("/契約/a.pdf")), QDir::toNativeSeparators(QStringLiteral("デスクトップ/契約")));
        QCOMPARE(RecentList::placeText(desktop + QStringLiteral("2/a.pdf")), QDir::toNativeSeparators(desktop + "2"));

        const auto restore = qScopeGuard([] {
            QSettings().remove("recent");
            theme::saveTextSize(0);
            theme::apply(theme::Mode::Light);
        });
        QTemporaryDir folder;
        QStringList files;
        QVariantMap times;
        const QString names[] = {QStringLiteral("業務委託契約書.pdf"), QStringLiteral("御見積書 12月分.pdf"), QStringLiteral("とても長い名前の書類：第78回 総会資料 参考資料および出席者名簿と当日の進行表（最終版の修正版）.pdf"), "invoice.pdf"};
        const QDateTime today = QDateTime::currentDateTime();
        const int days[] = {0, 1, 4, 400};
        for (int i = 0; i < 10; ++i) {
            QVERIFY(QDir(folder.path()).mkpath(QString::number(i)));
            files << folder.filePath(QString::number(i) + '/' + names[i % 4]);
            QVERIFY(QFile::copy(sample("contract.pdf"), files.last()));
            if (i < 9)
                times[files.last()] = today.addDays(-days[i % 4]);
        }
        QSettings().setValue("recent/files", files);
        QSettings().setValue("recent/times", times);
        for (const auto mode : {theme::Mode::Light, theme::Mode::Dark})
            for (int size = 0; size < 3; ++size) {
                theme::saveTextSize(size);
                theme::apply(mode);
                MainWindow window(*m_context);
                window.resize(1500, 1060);
                window.show();
                QVERIFY(QTest::qWaitForWindowExposed(&window));
                auto* rows = window.findChild<QListWidget*>("recentRows");
                QCOMPARE(rows->count(), 10);
                const QString suffix = QStringLiteral("-%1-%2").arg(mode == theme::Mode::Dark ? "dark" : "light").arg(size);
                shoot(window, "recent" + suffix);
                window.resize(900, 600); // 低い画面では、一覧の中でスクロールできる
                QTRY_VERIFY(rows->verticalScrollBar()->maximum() > 0);
                QVERIFY(rows->height() >= 2 * rows->sizeHintForRow(0));
                QCOMPARE(window.height(), 600);
                shoot(window, "recent-low" + suffix);
            }

        MainWindow window(*m_context);
        window.resize(1500, 1060);
        window.show();
        auto* rows = window.findChild<QListWidget*>("recentRows");
        QTest::mouseClick(rows->viewport(), Qt::LeftButton, {}, rows->visualItemRect(rows->item(1)).center());
        waitComplete(window);
        QCOMPARE(window.currentTab()->path(), files[1]);
        // 使ったものが一番上に来て、日時も変わる
        QCOMPARE(QSettings().value("recent/files").toStringList().first(), files[1]);
        QVERIFY(QSettings().value("recent/times").toMap().value(files[1]).toDateTime() >= today);
        QTest::keyClick(&window, Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!window.currentTab());
        QCOMPARE(rows->item(0)->data(Qt::UserRole).toString(), files[1]);
        // キーボードだけでも選んで開ける
        rows->setFocus();
        rows->setCurrentRow(2);
        QTest::keyClick(rows, Qt::Key_Return);
        waitComplete(window);
        QCOMPARE(window.currentTab()->path(), files[2]);
    }

    void about()
    {
        QDesktopServices::setUrlHandler("file", this, "rememberUrl");
        const auto restore = qScopeGuard([] {
            QDesktopServices::unsetUrlHandler("file");
            theme::saveTextSize(0);
            theme::apply(theme::Mode::Light);
        });
        for (const auto mode : {theme::Mode::Light, theme::Mode::Dark})
            for (int size = 0; size < 3; ++size) {
                theme::saveTextSize(size);
                theme::apply(mode);
                AboutDialog dialog;
                dialog.show();
                QVERIFY(QTest::qWaitForWindowExposed(&dialog));
                for (const QLabel* label : dialog.findChildren<QLabel*>())
                    if (label->isVisible()) {
                        QVERIFY2(label->width() >= label->minimumSizeHint().width(), qPrintable(label->text()));
                        QVERIFY2(label->height() >= (label->hasHeightForWidth() ? label->heightForWidth(label->width()) : label->sizeHint().height()), qPrintable(label->text()));
                    }
                shoot(dialog, QStringLiteral("about-%1-%2").arg(mode == theme::Mode::Dark ? "dark" : "light").arg(size));
                m_opened.clear();
                for (QPushButton* button : dialog.findChildren<QPushButton*>())
                    button->click();
                QCOMPARE(m_opened.size(), 2);
                const QByteArray expected[] = {"GNU AFFERO GENERAL PUBLIC LICENSE", "MuPDF"};
                for (int i = 0; i < 2; ++i) {
                    QFile file(m_opened[i].toLocalFile());
                    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(m_opened[i].toString()));
                    QVERIFY(file.fileName().endsWith(".txt"));
                    QVERIFY(file.readAll().contains(expected[i]));
                }
                QVERIFY(!dialog.findChild<QLabel*>("aboutError")->isVisible());
            }
    }

    void viewing()
    {
        MainWindow window(*m_context);
        window.resize(1500, 820);
        window.show();
        shoot(window, "welcome");
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        PageView* view = window.currentTab()->view();

        // 画面に出た紙面が、PDF を直接描いたものと同じか
        view->setZoom(1);
        waitComplete(window);
        const pdf::Document direct(*m_context, toPath(sample("contract.pdf")));
        const double dpr = view->devicePixelRatioF();
        const QImage shown = view->viewport()->grab().toImage();
        const pdf::Image expected = direct.render(0, float(96 * dpr));
        const int margin = int(std::lround(theme::kPageMargin * dpr));
        const int left = (shown.width() - expected.width) / 2;
        int best = 1 << 30;
        for (int dx = -1; dx <= 1; ++dx) {
            int different = 0;
            for (int y = 0; y < shown.height() - margin - 2; ++y)
                for (int x = 2; x < expected.width - 2; ++x) {
                    const QRgb a = shown.pixel(left + dx + x, margin + y);
                    const unsigned char* b = &expected.rgb[(size_t(y) * expected.width + x) * 3];
                    different += std::abs(qRed(a) - b[0]) > 40;
                }
            best = std::min(best, different);
        }
        QVERIFY2(best < 60, qPrintable(QString::number(best)));

        // 移動と、戻る・進む
        view->goToPage(1);
        QCOMPARE(view->currentPage(), 1);
        view->goBack();
        QCOMPARE(view->currentPage(), 0);
        view->goForward();
        QCOMPARE(view->currentPage(), 1);

        // 大きく拡大しても、見ていた場所が動かない
        view->goToPage(0);
        for (int i = 0; i < 12; ++i)
            view->zoomStep(1);
        waitComplete(window);
        QVERIFY(view->zoom() > 7);
        shoot(window, "zoomed");
        view->setFit(Fit::Page);
        waitComplete(window);
        QCOMPARE(view->currentPage(), 0);
        view->setOptions({Spread::Facing, true, 90});
        waitComplete(window);
        shoot(window, "rotated-spread");
    }

    // 上のタブを替えると道具の列が替わり、どのボタンにも絵と名前がある。狭い窓でも、道具がなくならない
    void modes()
    {
        MainWindow window(*m_context);
        window.resize(1600, 900);
        window.show();
        QVERIFY(!window.findChild<QTabBar*>("modeTabs")->isVisible()); // はじめの画面には出さない
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        auto* tabs = window.findChild<QTabBar*>("modeTabs");
        QCOMPARE(tabs->count(), 7);
        const auto strips = [&] {
            QList<ToolStrip*> found;
            for (ToolStrip* s : window.findChildren<ToolStrip*>())
                if (s->isVisible())
                    found << s;
            return found;
        };
        for (const int width : {1600, 1000}) {
            window.resize(width, 800);
            for (int i = 0; i < tabs->count(); ++i) {
                tabs->setCurrentIndex(i);
                waitComplete(window);
                QCOMPARE(int(window.mode()), i);
                QCOMPARE(view->editing()->mode(), i == int(MainWindow::Mode::Content) ? EditMode::Content : i == int(MainWindow::Mode::Form) ? EditMode::Form : EditMode::View);
                QCOMPARE(strips().size(), 2);
                for (ToolStrip* strip : strips()) {
                    int shown = 0;
                    for (QToolButton* b : strip->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
                        if (!b->isVisible())
                            continue;
                        ++shown;
                        QVERIFY2(strip->rect().contains(b->geometry()), qPrintable(b->text()));
                        QVERIFY2(!b->text().isEmpty() && (!b->defaultAction() || !b->icon().isNull()), qPrintable(b->text()));
                    }
                    QVERIFY(shown > 4);
                }
                shoot(window, QStringLiteral("mode-%1-%2").arg(width).arg(i));
            }
        }
        // 文字を大きくしても、道具の列からはみ出さない
        window.resize(1400, 860);
        theme::saveTextSize(2);
        theme::apply(theme::Mode::Dark);
        waitComplete(window);
        for (ToolStrip* strip : strips())
            for (QToolButton* b : strip->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly))
                QVERIFY(!b->isVisible() || strip->rect().contains(b->geometry()));
        tabs->setCurrentIndex(int(MainWindow::Mode::Stamp));
        waitComplete(window);
        shoot(window, "mode-large-dark");
        theme::saveTextSize(0);
        theme::apply(theme::Mode::Light);
        window.setMode(MainWindow::Mode::View);

        // 紙面の側で種類が変わったときも、タブが合う
        view->editing()->setMode(EditMode::Form);
        QCOMPARE(window.mode(), MainWindow::Mode::Form);
        view->editing()->setMode(EditMode::View);
        QCOMPARE(window.mode(), MainWindow::Mode::View);
        view->marks()->setTool(Tool::Rectangle);
        QCOMPARE(window.mode(), MainWindow::Mode::Mark);
        tabs->setCurrentIndex(0);
        QCOMPARE(view->marks()->tool(), Tool::Select);
    }

    // PC に入っている書体を選んで、文字を直し、書き足す
    void installedTypefaces()
    {
        QElapsedTimer clock;
        clock.start();
        const auto& families = installedFonts();
        qInfo("書体 %d 種類、%lld ミリ秒", int(families.size()), clock.elapsed());
        QVERIFY(families.size() >= 2 && families.front().japanese); // 少なくとも、同梱の書体がある
        for (const FontFamily& f : families)
            for (const FontFace& face : f.faces) {
                QVERIFY(!f.name.isEmpty() && !face.style.isEmpty() && !face.keys.isEmpty());
                pdf::AddedFont usable(face.file); // 一覧に出した書体は、すべて PDF に入れられる
                QVERIFY2(!f.japanese || usable.encode(U'あ'), qPrintable(f.name));
            }
        MainWindow window(*m_context);
        window.resize(1400, 900);
        window.show();
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        EditLayer* edit = view->editing();
        auto* bar = window.findChild<EditBar*>();
        window.setMode(MainWindow::Mode::Content);
        waitComplete(window);
        const QList<QComboBox*> boxes = bar->panel()->findChildren<QComboBox*>();
        QComboBox *fonts = boxes[0], *faces = boxes[1];
        QVERIFY(fonts->count() > int(families.size()));
        const auto choose = [](QComboBox* box, int i) {
            box->setCurrentIndex(i);
            emit box->activated(i);
        };
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        std::vector<pdf::TextLine> lines;
        const auto lineWith = [&](const QString& text) -> const pdf::TextLine* {
            tab->perform([&](pdf::Document& d) { lines = pdf::listLines(d, 0); });
            for (const pdf::TextLine& l : lines)
                if (QString::fromStdString(l.text).contains(text))
                    return &l;
            return nullptr;
        };
        const pdf::TextLine* title = lineWith(QStringLiteral("業務委託契約書"));
        QVERIFY(title);
        const QPoint middle = at((title->area.x0 + title->area.x1) / 2, (title->area.y0 + title->area.y1) / 2);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, middle);
        QVERIFY(edit->selectedLine());

        fonts->showPopup();
        QCoreApplication::processEvents();
        QTest::qWait(300);
        shoot(*fonts->view()->window(), "typeface-list");
        fonts->hidePopup();

        // 一覧の太字を選ぶ
        const QString name = fonts->findText(QStringLiteral("游ゴシック")) > 0 ? QStringLiteral("游ゴシック") : QStringLiteral("BIZ UDゴシック");
        choose(fonts, fonts->findText(name));
        QTRY_VERIFY((title = lineWith(QStringLiteral("業務委託契約書"))) && QString::fromStdString(title->font).contains("Gothic"));
        waitComplete(window);
        QTRY_COMPARE(fonts->currentText(), name); // 選んだ行の書体の名前と太さが出る
        QVERIFY(faces->count() > 1);
        choose(faces, faces->count() - 1);
        QTRY_VERIFY((title = lineWith(QStringLiteral("業務委託契約書"))) && QString::fromStdString(title->font).contains("Bold"));
        waitComplete(window);
        QTRY_COMPARE(faces->currentIndex(), faces->count() - 1);
        shoot(window, "typeface");

        // 書き足す文字は、入力している間も選んだ書体で見え、途中で変えられる
        edit->startAddingText({installedFonts().front().faces.front().file, 20, Qt::black, installedFonts().front().faces.front().screen});
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(100, 420));
        auto* editor = view->viewport()->findChild<QPlainTextEdit*>();
        QVERIFY(editor && edit->addingText());
        editor->insertPlainText(QStringLiteral("薔薇と檸檬（髙﨑）"));
        const int mincho = std::max(1, fonts->findText(QStringLiteral("游明朝")));
        fonts->setFocus();
        choose(fonts, mincho);
        QCoreApplication::processEvents();
        QVERIFY(edit->addingText()); // 書体を選んでいる間に、入力が終わらない
        // 変換中の文字も、文字を書く場所に、同じ書体で出る
        editor->setFocus();
        QInputMethodEvent composing(QStringLiteral("へんかんちゅうのながいもじ"), {{QInputMethodEvent::TextFormat, 0, 13, [] { QTextCharFormat f; f.setFontUnderline(true); return f; }()}});
        QApplication::sendEvent(editor, &composing);
        QVERIFY(editor->viewport()->rect().contains(editor->inputMethodQuery(Qt::ImCursorRectangle).toRect().center()));
        shoot(window, "typeface-typing");
        QInputMethodEvent done;
        done.setCommitString({});
        QApplication::sendEvent(editor, &done);
        edit->finishInput();
        QTRY_VERIFY(lineWith(QStringLiteral("薔薇と檸檬（髙﨑）")));

        // 縦書き
        edit->startAddingText({similarFont(true, false), 16, Qt::black, QFont("BIZ UDMincho"), true});
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(480, 420));
        view->viewport()->findChild<QPlainTextEdit*>()->insertPlainText(QStringLiteral("縦書き、「テスト」。\n二行目ー"));
        edit->finishInput();
        const pdf::TextLine* tall = nullptr;
        QTRY_VERIFY((tall = lineWith(QStringLiteral("縦書き、「テスト」"))) && tall->vertical);
        waitComplete(window);
        const QPoint column = at((tall->area.x0 + tall->area.x1) / 2, (tall->area.y0 + tall->area.y1) / 2);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, column);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, column);
        editor = nullptr;
        for (auto* e : view->viewport()->findChildren<QPlainTextEdit*>())
            if (e->isVisible())
                editor = e;
        QVERIFY(editor);
        shoot(window, "typeface-vertical-typing");
        editor->setPlainText(QStringLiteral("縦書き、「直しました」。"));
        edit->finishInput();
        QTRY_VERIFY((tall = lineWith(QStringLiteral("縦書き、「直しました」。"))) && tall->vertical);
        waitComplete(window);
        shoot(window, "typeface-vertical");
        QCOMPARE(tab->save(file), QString());

        // 長くしすぎて後ろの文字に重なったら、知らせる
        QSignalSpy warned(tab, &DocumentTab::textEdited);
        QVERIFY(lineWith(QStringLiteral("会議用マイク")));
        const pdf::TextLine cell = *lineWith(QStringLiteral("会議用マイク"));
        const QPoint inCell = at((cell.area.x0 + cell.area.x1) / 2, (cell.area.y0 + cell.area.y1) / 2);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, inCell);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, inCell);
        editor = nullptr;
        for (auto* e : view->viewport()->findChildren<QPlainTextEdit*>())
            if (e->isVisible())
                editor = e;
        QVERIFY(editor);
        editor->setPlainText(QStringLiteral("会議用マイクとスピーカー"));
        edit->finishInput();
        QTRY_COMPARE(warned.count(), 1);
        QVERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("重なって")));
    }

    // 貼り付けた文字の幅を保つ
    void pastingWidth()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1400, 1000);
        window.show();
        window.openFile(file);
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        view->setFit(Fit::None);
        view->setZoom(1);
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        MarkLayer* marks = view->marks();
        auto* bar = window.findChild<MarkBar*>();
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        const auto typing = [&]() -> QPlainTextEdit* {
            for (auto* e : view->viewport()->findChildren<QPlainTextEdit*>())
                if (e->isVisible())
                    return e;
            return nullptr;
        };
        const QString lines = QStringLiteral("貼り付けた文字の一行目はこのくらいの長さ\n\n三行目");
        const QString para = QString(QStringLiteral("とても長い段落の文字をそのまま貼り付けます。")).repeated(8);
        const QSizeF sheet = view->pageSize(0);
        const auto paste = [&](const QString& text) {
            QApplication::clipboard()->setText(text);
            QTest::keyClick(typing(), Qt::Key_V, Qt::ControlModifier);
        };
        const auto callout = [&](QPointF tip, QPointF to) {
            bar->tools()[int(Tool::Callout)]->trigger();
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(tip.x(), tip.y()));
            QTest::mouseMove(view->viewport(), at((tip.x() + to.x()) / 2, (tip.y() + to.y()) / 2));
            QTest::mouseMove(view->viewport(), at(to.x(), to.y()));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(to.x(), to.y()));
        };
        const auto boxOf = [](const stamp::MarkSpec& s) { return QRectF(s.center - QPointF(s.size.width(), s.size.height()) / 2, s.size); };
        const auto done = [&]() -> stamp::MarkSpec {
            QTest::keyClick(typing(), Qt::Key_Escape);
            [&] { QTRY_VERIFY(marks->marksOn(0).size() == 1 && marks->selected() && marks->selected()->spec); }();
            return marks->selected() ? *marks->selected()->spec : stamp::MarkSpec();
        };
        const auto erase = [&] {
            view->setFocus();
            QTest::keyClick(view, Qt::Key_Delete);
            QTRY_VERIFY(marks->marksOn(0).empty());
        };
        // 貼り付けた文字の幅が、線の長さや紙の端までの長さに関係なく、そのまま残る
        for (const double x : {200.0, 400.0, 570.0}) {
            callout({150, 330}, {x, 290});
            QVERIFY(typing());
            paste(lines);
            const stamp::MarkSpec spec = done();
            const QSizeF natural = stamp::drawText(lines, spec.style, 0).size;
            QVERIFY(std::abs(spec.size.width() - natural.width()) < 0.5 && std::abs(spec.size.height() - natural.height()) < 0.5);
            QVERIFY(QRectF({0, 0}, sheet).contains(boxOf(spec)));
            erase();
        }
        // 右端の近くを指していても、枠が線の先を隠さない
        callout({500, 300}, {560, 290});
        paste(lines);
        stamp::MarkSpec spec = done();
        QVERIFY(!spec.wraps() && !boxOf(spec).contains(spec.strokes[0][0]) && QRectF({0, 0}, sheet).contains(boxOf(spec)));
        shoot(window, "paste-callout-edge");
        erase();
        // 紙より長い段落は折り返し、すべての行が枠に入る
        callout({150, 330}, {570, 290});
        paste(para);
        spec = done();
        QVERIFY(spec.size.width() > sheet.width() / 3 && boxOf(spec).right() < sheet.width() + 1);
        QCOMPARE(spec.size, stamp::drawText(para, spec.style, spec.size.width()).size);
        erase();
        // 縦書き
        callout({300, 200}, {400, 780});
        typing()->clear();
        for (auto* b : window.findChildren<TextFormatBar*>())
            if (b->isVisible())
                for (auto* w : b->writing()->findChildren<QToolButton*>())
                    if (w->text() == QStringLiteral("縦書き"))
                        QTest::mouseClick(w, Qt::LeftButton);
        paste(lines);
        spec = done();
        QVERIFY(spec.style.vertical && !spec.wraps() && QRectF({0, 0}, sheet).contains(boxOf(spec)));
        erase();
        // 大きさを変えても、折り返していない枠は折り返さない。枠の端を引くと、その幅で折り返す
        callout({100, 330}, {160, 290});
        for (auto* b : window.findChildren<TextFormatBar*>())
            if (b->isVisible())
                for (auto* w : b->writing()->findChildren<QToolButton*>())
                    if (w->text() == QStringLiteral("横書き"))
                        QTest::mouseClick(w, Qt::LeftButton);
        paste(lines);
        spec = done();
        stamp::MarkStyle larger = spec.style;
        larger.fontSize = 16;
        marks->setStyle(larger);
        QTRY_COMPARE(marks->selected()->spec->style.fontSize, 16.0);
        QVERIFY(!marks->selected()->spec->wraps());
        marks->replaceText(0, marks->selected()->info.id, lines + QStringLiteral("に、一覧から長い文字を足したとき"));
        QTRY_VERIFY(marks->selected()->spec->text.endsWith(QStringLiteral("とき")));
        QVERIFY(!marks->selected()->spec->wraps());
        spec = *marks->selected()->spec;
        spec.resize({150, 10});
        QVERIFY(std::abs(spec.size.width() - 150) < 0.5);
        QCOMPARE(spec.size, stamp::drawText(spec.text, spec.style, 150).size);
        erase();
        // 変換中の文字に合わせて、欄が広がる
        callout({100, 330}, {160, 290});
        const int narrow = typing()->width();
        QInputMethodEvent composing(QStringLiteral("へんかんちゅうのながいもじをうっているところ"), {});
        QApplication::sendEvent(typing(), &composing);
        QVERIFY(typing()->width() > narrow * 2);
        QInputMethodEvent nothing;
        QApplication::sendEvent(typing(), &nothing);
        QTest::keyClick(typing(), Qt::Key_Escape);

        // 本文に足す文字も、紙の外に出ない
        EditLayer* edit = view->editing();
        edit->startAddingText({similarFont(true, false), 12, Qt::black, QFont("BIZ UDMincho")});
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(500, 420));
        QVERIFY(typing());
        paste(para);
        QCOMPARE(typing()->horizontalScrollBar()->maximum(), 0);
        edit->finishInput();
        std::vector<pdf::TextLine> added;
        window.currentTab()->perform([&](pdf::Document& d) { added = pdf::listLines(d, 0); });
        QVERIFY(std::ranges::count_if(added, [](const pdf::TextLine& l) { return l.area.y0 > 400; }) > 2);
        for (const pdf::TextLine& l : added)
            QVERIFY(l.area.x1 < sheet.width());
        waitComplete(window);
        shoot(window, "paste-body");
    }

    // すべての機能が、メニューのどこかにある
    // 文字を入力している間は、どこでも書式の道具が出て、縦書き・横書き、大きさ、位置を変えられる
    void typingTools()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1400, 1000);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        view->setFit(Fit::None);
        view->setZoom(1);
        waitComplete(window);
        MarkLayer* marks = view->marks();
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        const auto typing = [&]() -> QPlainTextEdit* {
            for (auto* e : view->viewport()->findChildren<QPlainTextEdit*>())
                if (e->isVisible())
                    return e;
            return nullptr;
        };
        const auto shown = [&]() -> TextFormatBar* {
            for (auto* b : window.findChildren<TextFormatBar*>())
                if (b->isVisible())
                    return b;
            return nullptr;
        };
        const auto turn = [&](const QString& name) {
            for (auto* b : shown()->writing()->findChildren<QToolButton*>())
                if (b->text() == name)
                    QTest::mouseClick(b, Qt::LeftButton);
        };

        // 書き込みの文字
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        auto* bar = window.findChild<MarkBar*>();
        bar->tools()[int(Tool::Text)]->trigger();
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(400, 250));
        QVERIFY(typing() && shown());
        QVERIFY(!shown()->geometry().intersects(QRect(typing()->mapTo(&window, QPoint()), typing()->size())));
        turn(QStringLiteral("横書き"));
        shown()->size()->setValue(16);
        typing()->insertPlainText(QStringLiteral("はじめは横書き"));
        shoot(window, "typing-across");
        turn(QStringLiteral("縦書き"));
        typing()->setPlainText(QStringLiteral("令和8年12月14日、\n「縦書き」のテスト。ー（長音）"));
        QVERIFY(typing()->height() > typing()->width());
        shoot(window, "typing-down");
        // 上下のキーで前後の文字、左右のキーで隣の列へ動く
        QTest::keyClick(typing(), Qt::Key_Home, Qt::ControlModifier);
        QTest::keyClick(typing(), Qt::Key_Down);
        QTest::keyClick(typing(), Qt::Key_Down);
        QCOMPARE(typing()->textCursor().position(), 2);
        QTest::keyClick(typing(), Qt::Key_Left);
        QCOMPARE(typing()->textCursor().position(), 14); // 2 列目の 3 文字目（12 は 1 マス）
        QTest::keyClick(typing(), Qt::Key_Right);
        QCOMPARE(typing()->textCursor().position(), 2);
        // 押した場所にカーソルが移る
        const double em = double(typing()->font().pixelSize());
        QTest::mouseClick(typing()->viewport(), Qt::LeftButton, {}, {typing()->viewport()->width() - 10, int(em * 1.2)});
        QCOMPARE(typing()->textCursor().position(), 1);
        // 変換中の文字も縦に並び、候補はその近くに出る
        QInputMethodEvent composing(QStringLiteral("へんかん"), {{QInputMethodEvent::Cursor, 4, 1, {}}});
        QApplication::sendEvent(typing(), &composing);
        const QRect caret = typing()->inputMethodQuery(Qt::ImCursorRectangle).toRectF().toRect();
        QVERIFY(caret.top() > em * 4 && caret.center().x() > typing()->viewport()->width() / 2);
        shoot(window, "typing-down-composing");
        QInputMethodEvent none;
        QApplication::sendEvent(typing(), &none);
        // 右の欄ではなく道具のほうを押しても、入力は終わらない
        shown()->size()->setFocus();
        QCoreApplication::processEvents();
        QVERIFY(typing());
        shown()->size()->setValue(15);
        emit shown()->moved({-60, 40});
        const QPoint place = typing()->geometry().topRight();
        const bool fitted = typing()->geometry().bottom() < view->viewport()->height() - 2;
        emit shown()->finished();
        QVERIFY(!typing() && !shown());
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(1));
        QTRY_VERIFY(marks->selected());
        stamp::MarkSpec spec = *marks->selected()->spec;
        QVERIFY(spec.style.vertical);
        QCOMPARE(spec.style.fontSize, 15.0);
        const QPoint placed = view->viewportPoint(0, spec.center + QPointF(spec.size.width(), -spec.size.height()) / 2).toPoint();
        if (fitted) // 画面が低いと、打っている文字が見えるように欄だけがずれる
            QVERIFY((placed - place).manhattanLength() < 6); // 入力していた場所に置かれる
        waitComplete(window);
        shoot(window, "typing-down-done");
        // 直すときも同じ道具が出る。横書きに戻しても、打った文字は変わらない
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, at(spec.center.x(), spec.center.y()));
        QVERIFY(typing() && shown() && shown()->writing()->isVertical());
        turn(QStringLiteral("横書き"));
        view->finishInput();
        QTRY_VERIFY(marks->selected() && marks->selected()->spec && !marks->selected()->spec->style.vertical);
        QCOMPARE(marks->selected()->spec->text, spec.text);
        // ふせん
        bar->tools()[int(Tool::Note)]->trigger();
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(300, 500));
        QVERIFY(typing() && shown());
        turn(QStringLiteral("縦書き"));
        typing()->insertPlainText(QStringLiteral("ふせんも、縦に書けます。長い文章は、次の列へ折り返します。"));
        shoot(window, "typing-note");
        view->finishInput();
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(2));

        // 本文の文字。今ある行も、向きと場所を変えられる
        window.setMode(MainWindow::Mode::Content);
        view->editing()->setMode(EditMode::Content);
        waitComplete(window);
        std::vector<pdf::TextLine> lines;
        const auto lineWith = [&](const QString& text) -> const pdf::TextLine* {
            tab->perform([&](pdf::Document& d) { lines = pdf::listLines(d, 0); });
            for (const pdf::TextLine& l : lines)
                if (QString::fromStdString(l.text).contains(text))
                    return &l;
            return nullptr;
        };
        const QString title = QStringLiteral("業務委託契約書");
        const pdf::TextLine before = *lineWith(title);
        const auto open = [&](const pdf::TextLine& l) {
            const QPoint p = at(l.area.x0 + 6, l.area.y1 - 6); // ほかの行と重ならない端
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, p);
            QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, p);
        };
        open(before);
        QVERIFY(typing() && shown());
        shoot(window, "typing-line");
        turn(QStringLiteral("縦書き"));
        emit shown()->moved({400, 0});
        shoot(window, "typing-line-down");
        view->finishInput();
        const pdf::TextLine* after = nullptr;
        QTRY_VERIFY((after = lineWith(title)) && after->vertical);
        QCOMPARE(after->text, before.text);
        QVERIFY(std::abs(after->area.x0 - before.area.x0 - 300) < 8); // 400 画素 = 300 pt
        QVERIFY(std::abs(after->size - before.size) < 0.1);
        waitComplete(window);
        shoot(window, "typing-line-done");
        open(*after);
        QVERIFY(typing() && shown() && shown()->writing()->isVertical());
        turn(QStringLiteral("横書き"));
        shown()->size()->setValue(30);
        view->finishInput();
        QTRY_VERIFY((after = lineWith(title)) && !after->vertical);
        QVERIFY(std::abs(after->size - 30) < 0.1);
        waitComplete(window);
        // 段落を縦書きにする
        view->editing()->setParagraphMode(true);
        open(*lineWith(QStringLiteral("福岡株式会社")));
        QVERIFY(typing() && shown());
        const QString paragraph = typing()->toPlainText();
        turn(QStringLiteral("縦書き"));
        emit shown()->moved({560, 250});
        shoot(window, "typing-paragraph-down");
        view->finishInput();
        QTRY_VERIFY((after = lineWith(QStringLiteral("福岡株式会社"))) && after->vertical);
        QString whole;
        for (const pdf::TextLine& l : lines)
            if (l.vertical)
                whole += QString::fromStdString(l.text).trimmed();
        QCOMPARE(whole, paragraph);
        waitComplete(window);
        shoot(window, "typing-paragraph-done");

        // 入力欄
        pdf::Field field;
        field.name = "縦の欄";
        field.area = {460, 330, 500, 520};
        tab->worker()->edit([field](pdf::Document& d) { pdf::addField(d, 0, field, stamp::paintField); });
        pdf::Field many = field;
        many.name = "長い欄";
        many.multiline = true;
        many.fontSize = 12;
        many.area = {100, 600, 240, 720};
        tab->worker()->edit([many](pdf::Document& d) { pdf::addField(d, 0, many, stamp::paintField); });
        window.setMode(MainWindow::Mode::View);
        view->editing()->setMode(EditMode::View);
        QTRY_COMPARE(view->editing()->fieldsOn(0).size(), size_t(2));
        waitComplete(window);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(480, 400));
        QVERIFY(typing() && shown());
        turn(QStringLiteral("縦書き"));
        typing()->setPlainText(QStringLiteral("福岡市中央区12番"));
        shoot(window, "typing-field");
        view->finishInput();
        QTRY_VERIFY(view->editing()->fieldsOn(0)[0].vertical && view->editing()->fieldsOn(0)[0].value == "福岡市中央区12番");
        QCOMPARE(view->editing()->fieldsOn(0)[0].fontSize, 0.f); // 欄に合わせる設定は、そのまま残る
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(170, 650));
        QVERIFY(typing() && shown());
        turn(QStringLiteral("縦書き"));
        shown()->size()->setValue(14);
        typing()->setPlainText(QStringLiteral("二行以上を入力できる欄も縦書きにできます。\n右の列から左へ進みます。"));
        view->finishInput();
        QTRY_VERIFY(view->editing()->fieldsOn(0)[1].vertical);
        QCOMPARE(view->editing()->fieldsOn(0)[1].fontSize, 14.f);
        waitComplete(window);
        shoot(window, "typing-fields-done");
        QCOMPARE(tab->save(file), QString());
        pdf::Document saved(*m_context, toPath(file));
        QVERIFY(pdf::listFields(saved, 0)[1].vertical);

        // 縦書きの印鑑
        stamp::StampTemplate seal = stamp::stampFromText(QStringLiteral("取扱注意"), stamp::Shape::Rectangle);
        seal.vertical = true;
        std::swap(seal.width, seal.height);
        seal.rows.push_back({"{date:yyyy.MM.dd}", 0.6});
        const auto again = stamp::StampTemplate::fromJson(seal.toJson());
        QVERIFY(again && again->vertical);
        stamp::StampValues values;
        values.when = QDateTime(QDate(2026, 12, 14), QTime(9, 0));
        StampEditor editor(*again, values);
        editor.show();
        shoot(editor, "stamp-down");
    }

    void menus()
    {
        MainWindow window(*m_context);
        QStringList found;
        const std::function<void(const QMenu*)> walk = [&](const QMenu* menu) {
            for (const QAction* a : menu->actions())
                if (a->menu())
                    walk(a->menu());
                else if (!a->isSeparator())
                    found << a->text();
        };
        for (const QAction* a : window.menuBar()->actions())
            walk(a->menu());
        for (const char* text :
             {"開く", "保存", "名前を付けて保存…", "サイズを小さくして保存…", "Web 用に最適化して保存…", "パスワードを付けて保存…", "パスワードを外して保存…", "PDF と画像をまとめる…", "Word・Excel などを PDF にする…",
              "コピーした画像から PDF を作る…", "白紙の PDF を作る…", "閉じたタブをもう一度開く", "ファイルを読み直す", "ファイルのあるフォルダを開く", "ほかの形式に変換…", "長期保存用（PDF/A）で保存…", "添付ファイル…", "文書の情報…", "印刷", "閉じる", "終了", "元に戻す", "やり直す", "コピー",
              "このページの文字をすべて選択", "範囲を画像としてコピー", "言葉を探す", "次の結果", "前の結果", "フォルダの中の PDF を検索…", "文字と画像を直す", "文字を探して置き換え…", "画像を入れる…",
              "リンクを作る…", "Word に変換して大きく書き直す…", "大きくする", "小さくする", "100%", "横幅に合わせる", "ページ全体を見る", "1 ページずつ", "見開き", "見開き（表紙は 1 ページ）",
              "右とじ（縦書きの本など）", "表示を右に回す", "表示を左に回す", "左の一覧", "右の設定の欄", "道具の列をたたむ", "ボタンの並びと大きさを変える…", "新しいウィンドウを開く", "今のタブを新しいウィンドウへ移す", "印鑑を文字で作る…", "印鑑を画像から作る…",
              "印鑑に入れる名前の設定…", "割印を押す…", "画面いっぱいに見る", "スライドショー", "紙をつかんで動かす", "ここから読み上げる",
#ifdef Q_OS_WIN
              "Windows に合わせる",
#else
              "パソコンの設定に合わせる",
#endif
              "明るい", "暗い",
              "印鑑を押す", "ほかのページの同じ場所にも押す…", "選ぶ", "文字を書く", "蛍光ペン", "下線", "取り消し線", "ふせん", "手書き", "直線", "矢印", "四角", "丸", "吹き出し（指す場所から引く）",
              "多角形（ダブルクリックで終わる）", "折れ線（ダブルクリックで終わる）", "長さを測る", "面積を測る（ダブルクリックで終わる）", "チェックや ○ × の印を付ける", "画像を貼る…", "書き込みを紙面に焼き付ける…", "右に 90° 回す", "左に 90° 回す", "削除",
              "複製", "白紙を入れる", "PDF や画像を入れる…", "ほかの PDF のページと差し替える…", "別の PDF に取り出す…", "分割…", "余白を切り取る…", "切り取りを元に戻す", "ページ番号・日付を入れる…",
              "透かしを入れる…", "背景を付ける…", "用紙の大きさを変える…", "今のページのしおりを追加", "フォームを作る", "入力欄を自動で見つける…", "入力した内容を書き出す…", "入力する内容を読み込む…",
              "CSV から差し込んで PDF を作る…", "はじめの値に戻す…", "入力欄を紙面に焼き付ける…", "紙面を囲む", "選んでいる文字", "文字を探す・電話番号などを探す…", "ページ全体…", "印を付けた場所を消す…",
              "隠れた情報を消す…", "電子署名をする…", "電子署名を確かめる…", "自分用の証明書を作る…", "文字認識（OCR）…", "2 つの PDF を比べる…", "複数の PDF をまとめて処理…", "前のページ", "次のページ",
              "最初のページ", "最後のページ", "ページ番号を入力", "使い方ガイド", "前に見ていた場所へ戻る", "次に見ていた場所へ進む", "PagiSeal について"})
            QVERIFY2(found.count(QString::fromUtf8(text)) == 1, text);
    }

    static QAction* actionOf(MainWindow& window, const char* id)
    {
        for (QAction* a : window.findChildren<QAction*>())
            if (a->objectName() == id)
                return a;
        return nullptr;
    }
    static QToolButton* buttonOf(ToolStrip* strip, const QString& id)
    {
        for (QToolButton* b : strip->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly))
            if (b->defaultAction() && b->defaultAction()->objectName() == id)
                return b;
        return nullptr;
    }
    static ToolStrip* topStrip(MainWindow& window)
    {
        for (ToolStrip* s : window.findChildren<ToolStrip*>())
            if (s->defaults().contains("page-input"))
                return s;
        return nullptr;
    }

    // ［文字を足す］［文字を書く］を押したあと、もとの文字の上をクリックしても、すぐに打てる
    void addingOnText()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1400, 860);
        window.show();
        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        EditLayer* edit = view->editing();
        QRectF line;
        QString before;
        QCOMPARE(tab->perform([&](pdf::Document& d) {
            for (const pdf::TextLine& l : pdf::listLines(d, 0))
                if (l.text.find("福岡株式会社") != std::string::npos) {
                    line = QRectF(QPointF(l.area.x0, l.area.y0), QPointF(l.area.x1, l.area.y1));
                    before = QString::fromStdString(l.text);
                }
        }), QString());
        QVERIFY(!line.isEmpty());
        const auto click = [&](double part) { QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->viewportPoint(0, {line.left() + line.width() * part, line.center().y()}).toPoint()); };

        window.setMode(MainWindow::Mode::Content);
        waitComplete(window);
        auto* bar = window.findChild<EditBar*>();
        QToolButton* add = buttonOf(bar, "edit-text");
        QVERIFY(add && add->isVisible());
        QTest::mouseClick(add, Qt::LeftButton);
        click(0.5);
        QPlainTextEdit* input = edit->input();
        QVERIFY(input && input->isVisible());
        QTRY_VERIFY(input->hasFocus());
        QCOMPARE(input->toPlainText(), before);
        const int caret = input->textCursor().position();
        QVERIFY2(caret > 0 && caret < before.size(), qPrintable(QString::number(caret)));
        QTest::keyClicks(input, "ABC");
        shoot(window, "adding-on-text");
        QCOMPARE(input->toPlainText(), QString(before).insert(caret, "ABC"));
        QTest::keyClick(input, Qt::Key_Return);
        std::string whole;
        QCOMPARE(tab->perform([&](pdf::Document& d) { whole = d.pageText(0); }), QString());
        QVERIFY(whole.find("ABC") != std::string::npos);
        waitComplete(window);

        // 先に行を選んでいるとき
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->viewportPoint(0, {300, 8}).toPoint());
        click(0.2);
        QVERIFY(edit->selectedLine() && !edit->input());
        QTest::mouseClick(add, Qt::LeftButton);
        click(0.2);
        QVERIFY(edit->input());
        QTest::keyClick(edit->input(), Qt::Key_Escape);

        // 文字のない所では、新しい文字を書く
        QTest::mouseClick(add, Qt::LeftButton);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->viewportPoint(0, {300, 8}).toPoint());
        QVERIFY(edit->input() && edit->addingText() && edit->input()->toPlainText().isEmpty());
        QTest::keyClick(edit->input(), Qt::Key_Escape);

        // 書き込みの［文字を書く］
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        QToolButton* write = buttonOf(window.findChild<MarkBar*>(), "mark-text");
        QVERIFY(write && write->isVisible());
        QTest::mouseClick(write, Qt::LeftButton);
        click(0.5);
        QPlainTextEdit* note = nullptr;
        for (QPlainTextEdit* e : view->findChildren<QPlainTextEdit*>())
            if (e->isVisible())
                note = e;
        QVERIFY(note);
        QTRY_VERIFY(note->hasFocus());
        QTest::keyClicks(note, "XYZ");
        shoot(window, "writing-on-text");
        QCOMPARE(note->toPlainText(), QString("XYZ"));
        view->finishInput();
        QTRY_VERIFY(!view->marks()->marksOn(0).empty());
        tab->perform([](pdf::Document&) {});
    }

    // タブをほかのウィンドウに移しても、直した内容も元に戻す履歴も残る
    void movingTabs()
    {
        QTemporaryDir folder;
        const QString one = folder.filePath("one.pdf"), two = folder.filePath("two.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), one) && QFile::copy(sample("contract.pdf"), two));
        auto* first = new MainWindow(*m_context);
        first->setAttribute(Qt::WA_DeleteOnClose);
        first->resize(1300, 820);
        first->show();
        first->openFile(one);
        waitComplete(*first);
        DocumentTab* tab = first->currentTab();
        QVERIFY(!actionOf(*first, "window-move")->isEnabled());

        // 外から来たファイルは、最後に使ったウィンドウのタブで開く
        MainWindow::openLater({two});
        waitComplete(*first);
        auto* tabs = first->findChild<DocumentTabs*>();
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(MainWindow::all().size(), 1);
        MainWindow::openLater({one}); // もう開いているものは、そのタブを出す
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(first->currentTab(), tab);

        // 質問の画面が出ている間は待つ
        {
            QDialog dialog(first);
            dialog.setModal(true);
            dialog.show();
            MainWindow::openLater({two});
            QCOMPARE(first->currentTab(), tab);
            dialog.close();
            QTRY_VERIFY(first->currentTab() != tab);
            tabs->setCurrentWidget(tab);
        }

        // 直してから、打っている途中で移す
        first->setMode(MainWindow::Mode::Content);
        waitComplete(*first);
        PageView* view = tab->view();
        QVERIFY(buttonOf(first->findChild<EditBar*>(), "edit-text"));
        buttonOf(first->findChild<EditBar*>(), "edit-text")->click();
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->viewportPoint(0, {300, 8}).toPoint());
        QVERIFY(view->editing()->input());
        QTest::keyClicks(view->editing()->input(), "MOVED");
        const QPointer<MainWindow> second = first->moveTab(tab);
        QVERIFY(second);
        QCOMPARE(MainWindow::all().size(), 2);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(second->currentTab(), tab);
        waitComplete(*second);
        waitComplete(*first);
        std::string text;
        QCOMPARE(tab->perform([&](pdf::Document& d) { text = d.pageText(0); }), QString());
        QVERIFY(text.find("MOVED") != std::string::npos);
        QVERIFY(tab->isModified());
        QTRY_VERIFY(actionOf(*second, "undo")->isEnabled());
        QVERIFY(!actionOf(*first, "undo")->isEnabled()); // 元のウィンドウには、もう伝わらない
        shoot(*second, "moved-tab");

        // 移った先で続けて使える。元に戻すのは 1 回だけ効く
        second->setMode(MainWindow::Mode::Mark);
        QCOMPARE(view->editing()->mode(), EditMode::View);
        second->setMode(MainWindow::Mode::Content);
        QCOMPARE(view->editing()->mode(), EditMode::Content);
        QVERIFY(first->mode() != MainWindow::Mode::Form);
        actionOf(*second, "undo")->trigger();
        QCOMPARE(tab->perform([&](pdf::Document& d) { text = d.pageText(0); }), QString());
        QVERIFY(text.find("MOVED") == std::string::npos);
        QTRY_VERIFY(!tab->isModified());

        // 違うウィンドウで開いているファイルも、二重に開かない
        first->openFile(one);
        QCOMPARE(tabs->count(), 1);

        // 戻すと、空になったウィンドウは閉じる
        QCOMPARE(second->moveTab(tab, first), first);
        QCOMPARE(tabs->count(), 2);
        QTRY_VERIFY(!second);
        waitComplete(*first);

        // タブを外へ引くと、新しいウィンドウになる
        QTabBar* bar = tabs->tabBar();
        const QPoint from = bar->tabRect(tabs->indexOf(tab)).center();
        QTest::mousePress(bar, Qt::LeftButton, {}, from);
        QTest::mouseMove(bar, from + QPoint(0, 60));
        QTest::mouseMove(bar, from + QPoint(0, 200));
        QTest::mouseRelease(bar, Qt::LeftButton, {}, from + QPoint(0, 200));
        QTRY_COMPARE(MainWindow::all().size(), 2);
        QCOMPARE(tabs->count(), 1);
        const QPointer<MainWindow> third = MainWindow::all()[0] == first ? MainWindow::all()[1] : MainWindow::all()[0];
        QCOMPARE(third->currentTab(), tab);
        waitComplete(*third);
        // 元のウィンドウを先に閉じても、移ったタブは使える
        QPointer<MainWindow> gone = first;
        first->close();
        QTRY_VERIFY(!gone);
        third->setMode(MainWindow::Mode::Mark);
        view->goToPage(0);
        waitComplete(*third);
        third->close();
        QTRY_VERIFY(MainWindow::all().isEmpty());
    }

    // 打った直後に閉じても、変更を見落とさない。裏で反映しきる前に調べると、何も聞かずに閉じてしまう
    void closingRightAfterTyping()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(file);
        waitComplete(window);
        const QPointer<DocumentTab> tab = window.currentTab();
        tab->worker()->edit([](pdf::Document&) { QThread::msleep(300); }); // 裏の処理が混んでいるとき
        tab->worker()->addMark(0, [] {
            stamp::MarkSpec s;
            s.type = pdf::MarkType::Rectangle;
            s.center = {300, 400};
            s.size = {100, 60};
            return s.build();
        }());
        QString asked;
        QTimer::singleShot(600, &window, [&asked] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                asked = box->text();
                box->reject(); // ［やめる］
            }
        });
        QTest::keyClick(&window, Qt::Key_W, Qt::ControlModifier);
        QVERIFY(asked.contains("doc.pdf"));
        QVERIFY(tab && window.currentTab() == tab);
    }

    // 閉じたタブをもう一度開く。前に見ていたページと見え方で開く
    void reopening()
    {
        const auto restore = qScopeGuard([] { QSettings().remove("recent"); });
        QTemporaryDir folder;
        const QString one = folder.filePath("one.pdf"), two = folder.filePath("two.pdf"), gone = folder.filePath("gone.pdf");
        for (const QString& f : {one, two, gone})
            QVERIFY(QFile::copy(sample("contract.pdf"), f));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        for (const QString& f : {one, two, gone}) {
            window.openFile(f);
            waitComplete(window);
        }
        auto* tabs = window.findChild<DocumentTabs*>();
        tabs->setCurrentIndex(1);
        PageView* view = window.currentTab()->view();
        view->setOptions({Spread::FacingWithCover, true, 90});
        view->setZoom(0.6);
        view->goToPage(view->pageCount() - 1);
        const int page = view->currentPage();
        QVERIFY(page > 0);
        // Ctrl+Tab で、となりのタブへ移る
        view->setFocus();
        QTest::keyClick(view, Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(tabs->currentIndex(), 2);
        QTest::keyClick(&window, Qt::Key_W, Qt::ControlModifier);
        QVERIFY(QFile::remove(gone));
        tabs->setCurrentIndex(0);
        QTest::keyClick(&window, Qt::Key_W, Qt::ControlModifier);
        QTest::keyClick(&window, Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(tabs->count(), 0);

        QTest::keyClick(&window, Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
        waitComplete(window);
        QCOMPARE(window.currentTab()->path(), two);
        view = window.currentTab()->view();
        QVERIFY(view->options() == (LayoutOptions{Spread::FacingWithCover, true, 90}));
        QCOMPARE(view->fit(), Fit::None);
        QVERIFY(std::abs(view->zoom() - 0.6) < 0.001);
        QCOMPARE(view->currentPage(), page);
        QTest::keyClick(&window, Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
        waitComplete(window);
        QCOMPARE(window.currentTab()->path(), one);
        QCOMPARE(window.currentTab()->view()->fit(), Fit::Width);
        QTest::keyClick(&window, Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier); // 消えたファイルは飛ばす
        QCOMPARE(tabs->count(), 2);
        // 壊れた設定では、いつもの見え方にする
        for (const char* bad : {"", "1,9,1,0,0,0", "1,0,nan,0,0,0", "1,0,1,0,0,45", "2,0,1,0,0,0", "1,0,0,0,0,0"}) {
            const QString before = window.currentTab()->view()->look();
            window.currentTab()->view()->setLook(bad);
            QCOMPARE(window.currentTab()->view()->look(), before);
        }
    }

    // ほかのアプリがファイルを変えたら、読み直すか聞く
    void changedOutside()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf"), other = folder.filePath("other.pdf");
        QVERIFY(QFile::copy(sample("contract.pdf"), file) && QFile::copy(sample("vertical.pdf"), other));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(other);
        waitComplete(window);
        window.openFile(file);
        waitComplete(window);
        auto* tabs = window.findChild<DocumentTabs*>();
        tabs->tabBar()->moveTab(1, 0);
        const auto rewrite = [&](int pages) {
            pdf::Document d(*m_context);
            for (int i = 0; i < pages; ++i)
                pdf::insertBlankPage(d, i, {300, 400});
            d.saveAs(toPath(file));
            QFile f(file); // 書き込みが落ち着いた状態にする
            QVERIFY(f.open(QIODevice::ReadWrite) && f.setFileTime(QDateTime::currentDateTime().addSecs(-10 - pages), QFileDevice::FileModificationTime));
        };
        int asked = 0;
        const auto answer = [&](const QString& button) {
            QTimer::singleShot(700, &window, [&asked, button] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                    ++asked;
                    for (QAbstractButton* b : box->buttons())
                        if (b->text() == button) {
                            b->click();
                            return;
                        }
                }
            });
        };
        rewrite(7);
        answer(QStringLiteral("このまま見る"));
        window.openFile(file);
        QTest::qWait(900);
        QCOMPARE(asked, 1);
        QVERIFY(window.currentTab()->view()->pageCount() != 7);
        window.openFile(file); // 同じ変更については、もう聞かない
        QVERIFY(!QApplication::activeModalWidget());
        rewrite(5);
        answer(QStringLiteral("読み直す"));
        window.openFile(file);
        waitComplete(window);
        QCOMPARE(asked, 2);
        QCOMPARE(window.currentTab()->view()->pageCount(), 5);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 0); // 並びは変わらない
        // 自分で読み直す
        rewrite(3);
        actionOf(window, "reload")->trigger();
        waitComplete(window);
        QCOMPARE(window.currentTab()->view()->pageCount(), 3);
    }

    // 白紙の PDF
    void blankPages()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("blank.pdf");
        {
            pdf::Document d(*m_context);
            int at = 0;
            for (const auto ruling : {pdf::Ruling::None, pdf::Ruling::Across, pdf::Ruling::Down, pdf::Ruling::Grid})
                pdf::insertBlankPage(d, at++, {595.276f, 841.89f}, ruling);
            d.saveAs(toPath(file));
        }
        pdf::Document d(*m_context, toPath(file));
        QCOMPARE(d.pageCount(), 4);
        const auto crossings = [&](int page, bool down) { // 真ん中を横切る線の数
            const pdf::Image image = d.render(page, 144);
            int count = 0;
            bool was = false;
            for (int i = 0, n = down ? image.height : image.width; i < n; ++i) {
                // 線と平行に重ならないよう、少しずらした 2 本で見る
                const auto dark = [&](int shift) {
                    const int x = down ? image.width / 2 + shift : i, y = down ? i : image.height / 2 + shift;
                    return image.rgb[size_t(y * image.width + x) * 3] < 250;
                };
                const bool now = dark(0) && dark(7);
                count += now && !was;
                was = now;
            }
            return count;
        };
        QCOMPARE(crossings(0, true) + crossings(0, false), 0);
        QCOMPARE(crossings(1, true), 34); // (297 - 30) / 8 = 33 段
        QCOMPARE(crossings(1, false), 0);
        QCOMPARE(crossings(2, false), 19); // (210 - 30) / 10 = 18 行
        QCOMPARE(crossings(2, true), 0);
        QCOMPARE(crossings(3, true), 56);
        QCOMPARE(crossings(3, false), 39);

        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        StampLibrary stamps;
        QString opened;
        bool shown = false;
        whenDialog("tool-blank", [&shown](QDialog* d) { shown = true; d->reject(); });
        blankPdf(toolsFor(window, stamps, &opened));
        QVERIFY(shown && opened.isEmpty());

        // 写真を渡すと、まとめる画面に入る。PDF はそのまま開く
        const QString photo = folder.filePath(QStringLiteral("写真.png"));
        QImage picture(60, 40, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(photo));
        int rows = 0;
        whenDialog("combine-photo", [&rows](QDialog* d) {
            rows = d->findChild<QTableWidget*>()->rowCount();
            d->reject();
        });
        window.openFiles({file, photo});
        QCOMPARE(rows, 1);
        waitComplete(window);
        QCOMPARE(window.currentTab()->path(), file);
        shoot(window, "blank");
    }

    // 2 つ目に起動したほうから、先のほうへファイルを渡す
    void singleInstance()
    {
        const QString name = "PagiSealTest" + QString::number(QCoreApplication::applicationPid());
        const SingleInstance first(name);
        QVERIFY(first.isFirst());
        QStringList got;
        int times = 0;
        connect(&first, &SingleInstance::received, this, [&](const QStringList& files) {
            got = files;
            ++times;
        });
        const QStringList files{QStringLiteral("C:/書類/契約書 1.pdf"), QStringLiteral("D:/b&c.pdf")};
        // 実際と同じように、待っている側とは別の流れから送る
        const auto sendFrom = [&](const QStringList& list) {
            bool isFirst = true, sent = false;
            std::unique_ptr<QThread> thread(QThread::create([&] {
                const SingleInstance second(name);
                isFirst = second.isFirst();
                sent = !isFirst && second.send(list);
            }));
            thread->start();
            while (!thread->isFinished())
                QTest::qWait(10);
            return !isFirst && sent;
        };
        QVERIFY(sendFrom(files));
        QCOMPARE(got, files);
        QVERIFY(sendFrom({}));
        QVERIFY(got.isEmpty());
        QCOMPARE(times, 2);
    }

    // 全画面にすると、戻り方をしばらく出す
    void screenHint()
    {
        MainWindow window(*m_context);
        window.resize(1200, 800);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        auto* hint = window.findChild<QLabel*>("screenHint");
        QVERIFY(hint && !hint->isVisible());
        actionOf(window, "full-screen")->trigger();
        QVERIFY(window.isFullScreen());
        QTRY_VERIFY(hint->isVisible());
        QVERIFY(hint->text().contains("F11"));
        QTest::qWait(100);
        QVERIFY(std::abs(hint->geometry().center().x() - window.centralWidget()->width() / 2) < 3);
        shoot(window, "screen-hint");
        QTRY_VERIFY_WITH_TIMEOUT(!hint->isVisible(), 8000);
        QVERIFY(window.isFullScreen());
        actionOf(window, "full-screen")->trigger();
        QVERIFY(!window.isFullScreen());
        actionOf(window, "full-screen")->trigger();
        QVERIFY(hint->isVisible());
        actionOf(window, "full-screen")->trigger();
        QVERIFY(!hint->isVisible()); // 戻ったら、すぐに消す
    }

    // 右の設定の欄のボタンと、道具の列をたたむ操作
    void panelAndFold()
    {
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        for (const char* id : {"sidebar", "panel"}) {
            QToolButton* b = buttonOf(topStrip(window), id);
            QVERIFY2(b && b->isVisible(), id);
        }
        auto* markPanel = window.findChild<QWidget*>("sidePanel");
        QTRY_VERIFY(markPanel->isVisible());
        buttonOf(topStrip(window), "panel")->click();
        QVERIFY(!markPanel->isVisible());
        buttonOf(topStrip(window), "panel")->click();
        QVERIFY(markPanel->isVisible());

        auto* tabs = window.findChild<QTabBar*>("modeTabs");
        auto* area = window.findChild<MarkBar*>();
        auto* button = window.findChild<QToolButton*>("foldButton");
        shoot(window, "unfolded");
        const auto twice = [&](int i) {
            QTest::mouseClick(tabs, Qt::LeftButton, {}, tabs->tabRect(i).center());
            QTest::mouseDClick(tabs, Qt::LeftButton, {}, tabs->tabRect(i).center());
        };
        twice(1);
        QVERIFY(!area->isVisible() && tabs->isVisible());
        QCOMPARE(button->text(), QStringLiteral("道具を出す"));
        QTest::qWait(50);
        shoot(window, "folded");
        {
            MainWindow another(*m_context); // 次に開いたときも、たたんだまま
            another.show();
            another.openFile(sample("contract-gothic.pdf"));
            waitComplete(another);
            QVERIFY(!another.findChild<MarkBar*>()->isVisible());
        }
        twice(1);
        QVERIFY(area->isVisible());
        button->click();
        QVERIFY(!area->isVisible());
        button->click();
        QVERIFY(area->isVisible());
        QSettings().remove("view/foldTools");
    }

    // ボタンの並び・出すもの・大きさを変える
    void customTools()
    {
        QSettings().remove("toolbar");
        MainWindow window(*m_context);
        window.resize(1600, 860);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        ToolStrip* top = topStrip(window);
        QVERIFY(buttonOf(top, "open")->isVisible() && !buttonOf(top, "compress"));
        const auto rowOf = [](QListWidget* list, const QString& id) {
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->data(Qt::UserRole).toString() == id)
                    return i;
            return -1;
        };
        const auto press = [](ToolbarDialog* d, const QString& text) {
            for (QPushButton* b : d->findChildren<QPushButton*>())
                if (b->text() == text) {
                    b->click();
                    return true;
                }
            return false;
        };
        // 画面を出している間の操作を先に決めてから開く
        const auto with = [&](const char* name, const std::function<void(ToolbarDialog*)>& run) {
            bool done = false;
            QTimer::singleShot(200, this, [&] {
                auto* dialog = qobject_cast<ToolbarDialog*>(QApplication::activeModalWidget());
                if (dialog) {
                    run(dialog);
                    done = true;
                    shoot(*dialog, name);
                }
            });
            actionOf(window, "customize")->trigger();
            return done;
        };
        // すべての道具に、名札・絵・名前がある。同じ名札はない
        QVERIFY(with("toolbar-dialog", [&](ToolbarDialog* d) {
            auto* choices = d->findChild<QListWidget*>("toolChoices");
            auto* plan = d->findChild<QListWidget*>("toolPlan");
            auto* which = d->findChild<QComboBox*>("toolRow");
            QCOMPARE(which->count(), 8);
            for (int k = 0; k < which->count(); ++k) {
                which->setCurrentIndex(k);
                QStringList names, ids;
                for (QListWidget* list : {choices, plan})
                    for (int i = 0; i < list->count(); ++i) {
                        const QListWidgetItem* item = list->item(i);
                        const QString id = item->data(Qt::UserRole).toString();
                        if (id.isEmpty() || id == "|")
                            continue;
                        QVERIFY2(!item->icon().isNull(), qPrintable(item->text()));
                        QVERIFY2(!ids.contains(id), qPrintable(id));
                        QVERIFY2(!names.contains(item->text()), qPrintable(which->currentText() + item->text()));
                        ids << id;
                        names << item->text();
                    }
                QVERIFY(ids.size() > 90);
            }
            which->setCurrentIndex(0);
            choices->setCurrentRow(rowOf(choices, "compress"));
            plan->setCurrentRow(0);
            QVERIFY(press(d, QStringLiteral("加える →")));
            QCOMPARE(rowOf(plan, "compress"), 1);
            QCOMPARE(rowOf(choices, "compress"), -1);
            QVERIFY(press(d, QStringLiteral("前へ")));
            QCOMPARE(rowOf(plan, "compress"), 0);
            plan->setCurrentRow(rowOf(plan, "print"));
            QVERIFY(press(d, QStringLiteral("← 外す")));
            QVERIFY(buttonOf(top, "compress")->isVisible()); // 決める前に、後ろの画面へ出る
            QVERIFY(buttonOf(top, "compress")->x() < buttonOf(top, "open")->x());
            QVERIFY(!buttonOf(top, "print")->isVisible());
            QVERIFY(press(d, QStringLiteral("決定")));
        }));
        QVERIFY(QSettings().value("toolbar/top").toString().startsWith("1:compress,open,"));
        shoot(window, "custom-top");
        {
            MainWindow another(*m_context); // 次に起動したときも同じ
            another.resize(1600, 860);
            another.show();
            another.openFile(sample("contract-gothic.pdf"));
            waitComplete(another);
            QVERIFY(buttonOf(topStrip(another), "compress")->isVisible() && !buttonOf(topStrip(another), "print")->isVisible());
        }
        // やめたら、開く前に戻る
        QVERIFY(with("toolbar-dialog-size", [&](ToolbarDialog* d) {
            d->findChild<QComboBox*>()->setCurrentIndex(2);
            QCOMPARE(theme::toolIcon(), 36);
            QTest::qWait(50);
            shoot(window, "custom-large");
            d->findChild<QListWidget*>("toolPlan")->setCurrentRow(0);
            QVERIFY(press(d, QStringLiteral("← 外す")));
            QVERIFY(!buttonOf(top, "compress")->isVisible());
            d->reject();
        }));
        QCOMPARE(theme::savedIconSize(), 1);
        QVERIFY(buttonOf(top, "compress")->isVisible());
        QVERIFY(with("toolbar-dialog-reset", [&](ToolbarDialog* d) {
            QVERIFY(press(d, QStringLiteral("この列をはじめに戻す")));
            QVERIFY(press(d, QStringLiteral("決定")));
        }));
        QVERIFY(!QSettings().contains("toolbar/top"));
        QVERIFY(buttonOf(top, "print")->isVisible() && !buttonOf(top, "compress")->isVisible());

        // 文字を直す列とフォームの列は、別々に覚える。知らない名札は飛ばす
        QSettings().setValue("toolbar/form", "1:nothing,form-export,edit-select");
        window.setMode(MainWindow::Mode::Form);
        auto* edit = window.findChild<EditBar*>();
        QTRY_VERIFY(buttonOf(edit, "form-export") && buttonOf(edit, "form-export")->isVisible());
        window.setMode(MainWindow::Mode::Content);
        QTRY_VERIFY(!buttonOf(edit, "form-export")->isVisible() && buttonOf(edit, "edit-text")->isVisible());
        QSettings().remove("toolbar");
        // 番号の欄を外していても、番号で移動できる（押して何も起きないことがない）
        QSettings().setValue("toolbar/top", "1:open");
        MainWindow bare(*m_context);
        bare.show();
        bare.openFile(sample("contract-gothic.pdf"));
        waitComplete(bare);
        bool asked = false;
        QTimer::singleShot(200, this, [&] {
            if (QWidget* dialog = QApplication::activeModalWidget()) {
                asked = true;
                dialog->close();
            }
        });
        actionOf(bare, "go-to")->trigger();
        QVERIFY(asked);
        QSettings().remove("toolbar");
    }

    // ヘルプから使い方ガイドが開き、最近使ったファイルには残らない
    void guide()
    {
        QVERIFY(QFileInfo(guideFile()).isFile());
        MainWindow window(*m_context);
        window.show();
        for (QAction* a : window.findChildren<QAction*>())
            if (a->text() == QStringLiteral("使い方ガイド"))
                a->trigger();
        waitComplete(window);
        QCOMPARE(window.currentTab()->path(), guideFile());
        QVERIFY(window.currentTab()->view()->pageCount() > 10);
        window.close();
        QVERIFY(!QSettings().value("recent/files").toStringList().contains(guideFile()));
    }

    // チェック欄のある紙。線で描いた四角、表のます目、文字の「□」
    static void makeForm(const QString& path)
    {
        QPdfWriter writer(path);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setPageMargins({});
        writer.setResolution(72);
        QPainter painter(&writer);
        painter.setPen(QPen(Qt::black, 0.7));
        for (int i = 0; i < 4; ++i)
            painter.drawRect(QRectF(60, 100 + 30 * i, 11, 11));
        for (int i = 0; i < 4; ++i)
            painter.drawRect(QRectF(200 + 40 * i, 100, 40, 28));
        QFont font(QStringLiteral("BIZ UDGothic"));
        font.setPixelSize(14);
        painter.setFont(font);
        painter.drawText(QPointF(80, 110), QStringLiteral("はい"));
        painter.drawText(QPointF(200, 220), QStringLiteral("□同意します"));
        painter.drawEllipse(QRectF(60, 260, 40, 12));
    }

    void signs()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("form.pdf");
        makeForm(file);
        MainWindow window(*m_context);
        window.resize(1280, 860);
        window.show();
        window.openFile(file);
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        MarkLayer* marks = view->marks();
        auto* bar = window.findChild<MarkBar*>();
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        const auto click = [&](double x, double y) { QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->viewportPoint(0, {x, y}).toPoint()); };
        const auto shape = [&](const QString& name) {
            for (QToolButton* b : bar->panel()->findChildren<QToolButton*>())
                if (b->text() == name)
                    return b;
            return static_cast<QToolButton*>(nullptr);
        };
        const auto last = [&] { return *stamp::MarkSpec::fromJson(QByteArray::fromStdString(marks->marksOn(0).back().data)); };
        bar->tools()[int(Tool::Sign)]->trigger();
        QCOMPARE(marks->tool(), Tool::Sign);
        QVERIFY(shape(QStringLiteral("バツ"))->isVisible());

        // 枠の中なら、どこを押しても真ん中に、枠の大きさで付く。続けて付けられる
        click(62, 109);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(1));
        QVERIFY(last().sign == stamp::Sign::Check);
        QVERIFY2(QLineF(last().center, QPointF(65.5, 105.5)).length() < 0.5, qPrintable(QStringLiteral("%1 %2").arg(last().center.x()).arg(last().center.y())));
        QVERIFY(last().size.width() > 10 && last().size.width() < 14);
        QCOMPARE(marks->tool(), Tool::Sign);
        const std::pair<QString, stamp::Sign> others[] = {{QStringLiteral("バツ"), stamp::Sign::Cross}, {QStringLiteral("丸"), stamp::Sign::Circle}, {QStringLiteral("塗りつぶし"), stamp::Sign::Block}};
        for (int i = 0; i < 3; ++i) {
            shape(others[i].first)->click();
            click(66, 136 + 30 * i);
            QTRY_COMPARE(marks->marksOn(0).size(), size_t(2 + i));
            QVERIFY(last().sign == others[i].second);
            QVERIFY(QLineF(last().center, QPointF(65.5, 135.5 + 30 * i)).length() < 0.5);
        }
        // 文字の「□」
        shape(QStringLiteral("レ点"))->click();
        click(207, 215);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(5));
        QVERIFY(last().size.width() > 8 && last().size.width() < 15);
        QVERIFY(std::abs(last().center.x() - 207) < 1);
        // 表のます目では、真ん中に、決めた大きさで付く
        shape(QStringLiteral("丸"))->click();
        for (int i = 0; i < 4; ++i) {
            if (i == 1)
                shape(QStringLiteral("二重丸"))->click();
            if (i == 2)
                shape(QStringLiteral("三角"))->click();
            if (i == 3)
                shape(QStringLiteral("黒丸"))->click();
            click(210 + 40 * i, 108);
            QTRY_COMPARE(marks->marksOn(0).size(), size_t(6 + i));
            QVERIFY(QLineF(last().center, QPointF(220 + 40 * i, 114)).length() < 0.5);
            QCOMPARE(last().size.width(), 14.0);
        }
        // 枠のない場所では、押した場所に付く
        click(400, 500);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(10));
        QVERIFY(QLineF(last().center, QPointF(400, 500)).length() < 1);
        // 同じ場所をもう一度押しても増えない。形を替えて押すと、入れ替わる
        QTest::qWait(600);
        click(400, 500);
        shape(QStringLiteral("チェック"))->click();
        QTest::qWait(600);
        waitComplete(window);
        click(400, 500);
        QTRY_VERIFY(last().sign == stamp::Sign::Check);
        QCOMPARE(marks->marksOn(0).size(), size_t(10));
        waitComplete(window);
        shoot(window, "signs");
        // 選んで、形・大きさ・色を変えられる
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(marks->tool(), Tool::Select);
        marks->select(0, marks->marksOn(0).back());
        shape(QStringLiteral("バツ"))->click();
        QTRY_VERIFY(last().sign == stamp::Sign::Cross);
        auto style = marks->style();
        style.fontSize = 30;
        style.color = QColor(0xE00000);
        marks->setStyle(style);
        QTRY_COMPARE(last().size.width(), 30.0);
        QCOMPARE(last().style.color, QColor(0xE00000));
        // 保存して開き直しても残り、消すこともできる
        marks->deleteSelected();
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(9));
        QTest::keyClick(&window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(!window.currentTab()->isModified());
        const pdf::Document saved(*m_context, toPath(file));
        QCOMPARE(pdf::listMarks(saved, 0).size(), size_t(9));
    }

    void pictures()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("doc.pdf"), photo = folder.filePath(QStringLiteral("写真.jpg")), logo = folder.filePath("logo.png");
        QVERIFY(QFile::copy(sample("contract.pdf"), file));
        QImage big(4000, 3000, QImage::Format_RGB32);
        {
            QPainter painter(&big);
            QLinearGradient sky(0, 0, 0, 3000);
            sky.setColorAt(0, QColor(0x3A7BD5));
            sky.setColorAt(1, QColor(0xF6D365));
            painter.fillRect(big.rect(), sky);
            painter.setBrush(Qt::white);
            painter.drawEllipse(QPoint(2800, 900), 400, 400);
        }
        QVERIFY(big.save(photo, "JPEG", 95));
        QImage clear(200, 100, QImage::Format_ARGB32);
        clear.fill(Qt::transparent);
        {
            QPainter painter(&clear);
            painter.setBrush(QColor(0x0E7268));
            painter.drawEllipse(20, 10, 160, 80);
        }
        QVERIFY(clear.save(logo));

        MainWindow window(*m_context);
        window.resize(1280, 860);
        window.show();
        window.openFile(file);
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        MarkLayer* marks = view->marks();
        auto* bar = window.findChild<MarkBar*>();
        window.setMode(MainWindow::Mode::Mark);
        waitComplete(window);
        const auto last = [&] { return *stamp::MarkSpec::fromJson(QByteArray::fromStdString(marks->marksOn(0).back().data)); };
        bar->startPicture(photo);
        QCOMPARE(marks->tool(), Tool::Picture);
        QCOMPARE(window.mode(), MainWindow::Mode::Mark);
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        QTest::mouseMove(view->viewport(), at(300, 330));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(300, 330));
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(1));
        QVERIFY(last().isPicture());
        QVERIFY(std::abs(last().size.width() / last().size.height() - 4.0 / 3) < 0.01); // 縦横の割合は変わらない
        QTRY_VERIFY(marks->selected());
        // 大きな写真は縮めてから入れる
        QVERIFY(QImage::fromData(last().stamp.image).width() <= 2400);
        // 動かす・大きさを変える
        QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(300, 330));
        QTest::mouseMove(view->viewport(), at(320, 340));
        QTest::mouseMove(view->viewport(), at(350, 350));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(350, 350));
        QTRY_VERIFY(QLineF(last().center, QPointF(350, 350)).length() < 2);
        const QSizeF before = last().size;
        const QPointF corner = last().center + QPointF(before.width(), before.height()) / 2;
        QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(corner.x(), corner.y()));
        QTest::mouseMove(view->viewport(), at(corner.x() + 20, corner.y() + 15));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(corner.x() + 40, corner.y() + 30));
        QTRY_VERIFY(last().size.width() > before.width() + 10);
        QVERIFY(std::abs(last().size.width() / last().size.height() - 4.0 / 3) < 0.01);
        // 透明な画像を紙面に落とす
        QVERIFY(view->dropPicture(logo, at(130, 320)));
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(2));
        QVERIFY(!view->dropPicture(file, at(130, 320)));
        // コピーした画像を貼る
        QApplication::clipboard()->setImage(clear);
        QTest::mouseMove(view->viewport(), at(480, 280));
        QTest::qWait(100); // 実際の画面では、動いたことが少し遅れて届く
        QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(marks->marksOn(0).size(), size_t(3));
        QVERIFY(QLineF(last().center, QPointF(480, 280)).length() < 2);
        QTRY_VERIFY(marks->selected());
        waitComplete(window);
        shoot(window, "pictures");
        QTest::keyClick(&window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(!window.currentTab()->isModified());
        const pdf::Document saved(*m_context, toPath(file));
        QCOMPARE(pdf::listMarks(saved, 0).size(), size_t(3));
    }

    void slideShow()
    {
        MainWindow window(*m_context);
        window.resize(1200, 800);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        const auto start = [&] {
            for (QAction* a : window.actions())
                if (a->text() == QStringLiteral("スライドショー"))
                    a->trigger();
            return window.findChild<SlideShow*>();
        };
        QPointer<SlideShow> show = start();
        QVERIFY(show);
        QVERIFY(QTest::qWaitForWindowExposed(show));
        QVERIFY(show->isFullScreen());
        QCOMPARE(show->cursor().shape(), Qt::BitmapCursor); // 赤く光る点
        QTRY_VERIFY(show->isReady());
        shoot(*show, "slide-first");
        const QImage picture = show->grab().toImage();
        QCOMPARE(picture.pixelColor(2, picture.height() / 2), QColor(Qt::black));
        QCOMPARE(picture.pixelColor(picture.width() / 2, 4), QColor(Qt::white)); // 紙が画面の高さいっぱいになる
        QTest::mouseClick(show, Qt::LeftButton);
        QCOMPARE(show->page(), 1);
        QTRY_VERIFY(show->isReady());
        QTest::keyClick(show, Qt::Key_Left);
        QCOMPARE(show->page(), 0);
        QTest::keyClick(show, Qt::Key_B); // 黒くして休み、次のクリックで同じページに戻る
        QCOMPARE(show->grab().toImage().pixelColor(picture.width() / 2, picture.height() / 2), QColor(Qt::black));
        QTest::mouseClick(show, Qt::LeftButton);
        QCOMPARE(show->page(), 0);
        // 最後のページの次は終わりの画面。もう一度押すと閉じる
        QTest::keyClick(show, Qt::Key_Space);
        QTest::keyClick(show, Qt::Key_PageDown);
        QCOMPARE(show->page(), 2);
        shoot(*show, "slide-end");
        QVERIFY(show);
        QTest::mouseClick(show, Qt::LeftButton);
        QTRY_VERIFY(!show);
        QCOMPARE(view->currentPage(), 1); // 見ていたページに移っている
        // 自動でめくる
        view->goToPage(0);
        show = start();
        QVERIFY(show);
        QTRY_VERIFY(show->isReady());
        show->setInterval(1);
        QTRY_COMPARE_WITH_TIMEOUT(show->page(), 1, 3000);
        QTest::keyClick(show, Qt::Key_Escape);
        QTRY_VERIFY(!show);
        // ポインターの見た目
        if (const QString shots = qEnvironmentVariable("PAGISEAL_SHOTS"); !shots.isEmpty())
            QVERIFY(SlideShow::laserPointer(4).pixmap().save(shots + "/laser.png"));
    }

    // 蛍光ペン・下線・取り消し線は、縦書きの列にも、文字を選べない書類にも付けられる
    void verticalMarkers()
    {
        QTemporaryDir folder;
        // 縦書きの行、1 文字ずつ置いた縦の列、文字のない余白
        const QString file = folder.filePath("tall.pdf");
        {
            QPdfWriter writer(file);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setResolution(72);
            QPainter p(&writer);
            p.drawRect(20, 20, 10, 10);
        }
        const pdf::FontFile mincho = similarFont(true, false);
        {
            pdf::Document d(*m_context, toPath(file));
            pdf::addText(d, {{0, {{"縦書きの文章に線を引きます", {400, 100}, 18, 0, 0, 0, true}, {"二列目の文章です", {370, 100}, 18, 0, 0, 0, true}, {"横書きの文章", {180, 80}, 18, 0, 0, 0, false}}}}, mincho, false);
            float y = 40;
            for (const QChar c : QStringLiteral("一文字ずつ置いた列"))
                pdf::addText(d, {{0, {{QString(c).toStdString(), {60, y += 17}, 16, 0, 0, 0, false}}}}, mincho, false);
            d.saveAs(toPath(file));
        }
        MainWindow window(*m_context);
        window.resize(1300, 950);
        window.show();
        window.openFile(file);
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        view->setZoom(1);
        waitComplete(window);
        window.setMode(MainWindow::Mode::Mark);
        auto* bar = window.findChild<MarkBar*>();
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        size_t expected = 0;
        const auto draw = [&](Tool tool, QPointF from, QPointF to) {
            bar->tools()[int(tool)]->trigger();
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(from.x(), from.y()));
            QTest::mouseMove(view->viewport(), at((from.x() + to.x()) / 2, (from.y() + to.y()) / 2));
            QTest::mouseMove(view->viewport(), at(to.x(), to.y()));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(to.x(), to.y()));
            ++expected;
            QTRY_COMPARE(view->marks()->marksOn(0).size(), expected);
            waitComplete(window);
        };
        const auto last = [&] { return *stamp::MarkSpec::fromJson(QByteArray::fromStdString(view->marks()->marksOn(0).back().data)); };
        const auto tall = [](const QPolygonF& q) { return std::abs(q[1].y() - q[0].y()) > std::abs(q[1].x() - q[0].x()); };
        draw(Tool::Highlight, {409, 105}, {409, 190});
        QCOMPARE(last().quads.size(), size_t(1));
        QVERIFY(tall(last().quads[0]));
        QVERIFY(std::abs(last().quads[0].boundingRect().height() - 18 * 5) < 10); // 5 文字ぶん
        draw(Tool::Underline, {409, 195}, {379, 150}); // 1 列目の途中から、2 列目の途中まで
        QCOMPARE(last().quads.size(), size_t(2));
        QVERIFY(tall(last().quads[0]) && tall(last().quads[1]));
        QVERIFY(last().quads[0].boundingRect().right() > last().quads[1].boundingRect().right());
        draw(Tool::StrikeOut, {379, 192}, {379, 232});
        QVERIFY(tall(last().quads[0]));
        draw(Tool::Underline, {68, 50}, {68, 180}); // 1 文字ずつの列も、1 本の線になる
        QCOMPARE(last().quads.size(), size_t(1));
        QVERIFY(tall(last().quads[0]));
        draw(Tool::Highlight, {182, 74}, {282, 74});
        QVERIFY(!tall(last().quads[0]));
        // 文字のないところは、囲んだ範囲に付く
        draw(Tool::Highlight, {200, 300}, {220, 420});
        QVERIFY(tall(last().quads[0]));
        draw(Tool::Underline, {260, 300}, {280, 420});
        QVERIFY(tall(last().quads[0]));
        draw(Tool::Underline, {300, 300}, {420, 320});
        QVERIFY(!tall(last().quads[0]));
        draw(Tool::Highlight, {200, 480}, {200, 560}); // まっすぐなぞっただけでも付く
        QVERIFY(tall(last().quads[0]) && last().quads[0].boundingRect().width() > 8);
        draw(Tool::Underline, {260, 500}, {400, 500});
        QVERIFY(!tall(last().quads[0]) && last().quads[0].boundingRect().height() > 8);
        QCOMPARE(view->marks()->tool(), Tool::Underline); // 続けて引ける
        shoot(window, "markers");
    }

    // 写真の入った長い文書を、小さくする・Web 用に並べ直す
    void savingSmaller()
    {
        QTemporaryDir folder;
        const QString shots = qEnvironmentVariable("PAGISEAL_SHOTS"), place = shots.isEmpty() ? folder.path() : shots;
        const QString file = folder.filePath("photo.pdf");
        constexpr int kPages = 14;
        {
            QPdfWriter writer(file);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setResolution(300);
            QPainter p(&writer);
            QFont font("BIZ UDGothic");
            font.setPixelSize(50);
            p.setFont(font);
            QImage logo(300, 120, QImage::Format_RGB32);
            logo.fill(QColor(0x0F7468));
            for (int i = 0; i < kPages; ++i) {
                if (i > 0)
                    writer.newPage();
                p.drawText(100, 200, QStringLiteral("写真の入った書類　%1 ページ目").arg(i + 1));
                if (i > 0)
                    p.drawImage(QRect(1800, 60, 300, 120), logo); // 2 ページ目からの、どのページにもある絵
                if (i % 3 != 0)
                    continue;
                QImage photo(1500, 1000, QImage::Format_RGB32);
                for (int y = 0; y < photo.height(); ++y)
                    for (int x = 0; x < photo.width(); ++x) {
                        const int v = int(90 + 60 * std::sin((x + i * 40) / 130.0) + 50 * std::cos(y / 90.0)) + (x * 7 + y * 13) % 9;
                        photo.setPixel(x, y, qRgb(std::clamp(v + 40, 0, 255), std::clamp(v, 0, 255), std::clamp(220 - v, 0, 255)));
                    }
                p.drawImage(QRect(100, 400, 1500, 1000), photo);
            }
        }
        const pdf::Document source(*m_context, toPath(file));
        const auto make = [&](const char* name, int dpi, int quality, bool strong, bool web) {
            pdf::SaveOptions o;
            o.imageDpi = dpi;
            o.imageQuality = quality;
            o.subsetFonts = dpi > 0;
            o.strong = strong;
            o.web = web;
            const QString to = place + '/' + name;
            source.exportTo(toPath(to), o);
            const pdf::Document made(*m_context, toPath(to));
            if (made.wasRepaired() || made.pageCount() != kPages)
                return qint64(0);
            for (int i = 0; i < kPages; ++i)
                if (made.pageText(i) != source.pageText(i))
                    return qint64(0);
            return QFileInfo(to).size();
        };
        const qint64 before = QFileInfo(file).size();
        const qint64 web = make("web-photo.pdf", 0, 0, false, true), fine = make("small-fine.pdf", 220, 82, false, false), usual = make("small-usual.pdf", 150, 70, false, false),
                     strong = make("small-strong.pdf", 96, 45, true, false), both = make("web-photo-strong.pdf", 96, 45, true, true);
        qInfo("%lld -> web %lld, 220 %lld, 150 %lld, strong %lld, strong+web %lld", before, web, fine, usual, strong, both);
        QVERIFY(web > 0 && web < before * 11 / 10);
        QVERIFY(fine > 0 && usual > 0 && strong > 0 && both > 0);
        QVERIFY(usual <= fine && strong < usual * 3 / 4 && both < before / 4);
        // Web 用の並びでも、中身は同じに見える
        const pdf::Document made(*m_context, toPath(place + "/web-photo.pdf"));
        for (const int i : {0, 3, kPages - 1})
            QVERIFY(made.render(i, 60).rgb == source.render(i, 60).rgb);
        // 設定の画面
        QTimer::singleShot(300, this, [this] {
            if (QWidget* dialog = QApplication::activeModalWidget()) {
                dialog->findChild<QComboBox*>()->setCurrentIndex(2);
                QCoreApplication::processEvents();
                shoot(*dialog, "compression");
                static_cast<QDialog*>(dialog)->accept();
            }
        });
        const auto options = askCompression(nullptr);
        QVERIFY(options && options->strong && options->imageDpi == 96 && !options->web);
    }

    // スペースキーを押している間は、紙面をつかんで動かせる
    void handMode()
    {
        MainWindow window(*m_context);
        window.resize(900, 600);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        QWidget* paper = view->viewport();
        view->setZoom(3);
        view->setFocus();
        QScrollBar *down = view->verticalScrollBar(), *across = view->horizontalScrollBar();
        down->setValue(300);
        across->setValue(200);
        const QPoint from(400, 300), to(340, 220);
        const int px = int(std::lround(view->devicePixelRatioF()));
        const auto drag = [&] {
            QTest::mousePress(paper, Qt::LeftButton, {}, from);
            QTest::mouseMove(paper, to);
        };

        // 書き込みの道具を選んでいても、動かすだけで何も書かない
        view->marks()->setTool(Tool::Rectangle);
        const int x = across->value(), y = down->value();
        QTest::keyPress(view, Qt::Key_Space);
        QVERIFY(view->handActive());
        QCOMPARE(down->value(), y); // 前のように 1 画面分は送らない
        QCOMPARE(paper->cursor().shape(), Qt::OpenHandCursor);
        drag();
        QCOMPARE(paper->cursor().shape(), Qt::ClosedHandCursor);
        QVERIFY(std::abs(across->value() - x - 60 * px) <= px);
        QVERIFY(std::abs(down->value() - y - 80 * px) <= px);
        // 先にキーを離しても、マウスを離すまで続く
        QTest::keyRelease(view, Qt::Key_Space);
        QTest::mouseMove(paper, to - QPoint(0, 20));
        QVERIFY(std::abs(down->value() - y - 100 * px) <= px);
        QTest::mouseRelease(paper, Qt::LeftButton, {}, to - QPoint(0, 20));
        QVERIFY(!view->handActive());
        QCOMPARE(view->marks()->tool(), Tool::Rectangle);
        QVERIFY(!view->marks()->isDragging() && !view->marks()->selected());

        // ホイールで、カーソルの下を中心に拡大する
        const auto wheel = [&](int delta) {
            QWheelEvent event(from, paper->mapToGlobal(from), {}, {0, delta}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(paper, &event);
        };
        const double zoom = view->zoom();
        QTest::keyPress(view, Qt::Key_Space);
        wheel(120);
        QVERIFY(view->zoom() > zoom * 1.1);
        wheel(-120);
        QVERIFY(std::abs(view->zoom() - zoom) < 0.01);
        QTest::keyRelease(view, Qt::Key_Space);
        wheel(120);
        QVERIFY(std::abs(view->zoom() - zoom) < 0.01); // 離したら、ふつうの送り

        // ボタンで選んだときも同じ。ほかの道具を選ぶと終わる
        view->setHandTool(true);
        const int before = down->value();
        drag();
        QTest::mouseRelease(paper, Qt::LeftButton, {}, to);
        QVERIFY(down->value() != before);
        view->marks()->setTool(Tool::Ellipse);
        QVERIFY(!view->handTool());
        view->marks()->setTool(Tool::Select);

        // 文字を入れる場所では、空白が入る
        QLineEdit box(&window);
        box.show();
        box.setFocus();
        QTest::keyClicks(&box, "a b");
        QCOMPARE(box.text(), QStringLiteral("a b"));
        QVERIFY(!view->handActive());
    }

    void selectAndCopy()
    {
        MainWindow window(*m_context);
        window.resize(1500, 820);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        PageView* view = window.currentTab()->view();
        view->setZoom(1);
        waitComplete(window);

        const pdf::Document direct(*m_context, toPath(sample("contract.pdf")));
        const auto chars = direct.textChars(0);
        const auto hit = pdf::findText(pdf::foldForSearch(chars), pdf::foldForSearch(std::u32string(U"博多商事"))).at(0);
        const double s = 96.0 / 72;
        const double left = (view->viewport()->width() - direct.pageSizes().at(0).width * s) / 2;
        const auto center = [&](int i) {
            const fz_quad q = chars[size_t(i)].quad;
            return QPointF(left + (q.ul.x + q.lr.x) / 2 * s, theme::kPageMargin + (q.ul.y + q.lr.y) / 2 * s).toPoint();
        };
        QTest::mousePress(view->viewport(), Qt::LeftButton, {}, center(hit.first));
        QTest::mouseMove(view->viewport(), center(hit.last));
        QMouseEvent move(QEvent::MouseMove, center(hit.last), view->viewport()->mapToGlobal(center(hit.last)), Qt::NoButton,
                         Qt::LeftButton, {});
        QApplication::sendEvent(view->viewport(), &move);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, center(hit.last));
        QVERIFY(view->hasSelection());
        view->copySelection();
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("博多商事"));
        view->selectPageText();
        view->copySelection();
        QTRY_VERIFY(QApplication::clipboard()->text().contains("30000"));
    }

    void search()
    {
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        tab->showSearch();
        auto* list = tab->findChild<QListWidget*>();
        QLineEdit* input = list->parentWidget()->findChild<QLineEdit*>();
        input->setText(QStringLiteral("１５０００"));
        QTRY_COMPARE(list->count(), 1);
        QVERIFY(list->item(0)->text().contains("15000"));
        waitComplete(window);
        shoot(window, "search");
        input->setText(QStringLiteral("この言葉はありません"));
        QTRY_COMPARE(list->count(), 0);
    }

    void password()
    {
        MainWindow window(*m_context);
        window.show();
        window.openFile(sample("encrypted.pdf"));
        DocumentTab* tab = window.currentTab();
        QTRY_COMPARE(tab->currentIndex(), 1);
        auto* input = tab->widget(1)->findChild<QLineEdit*>();
        input->setText("1111");
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(tab->currentIndex(), 1);
        shoot(window, "password");
        input->setText("0000");
        QTest::keyClick(input, Qt::Key_Return);
        waitComplete(window);
    }

    // 処理の途中で閉じても、止まったり落ちたりしない
    void closeWhileBusy()
    {
        for (int i = 0; i < 20; ++i) {
            MainWindow window(*m_context);
            window.show();
            window.openFile(sample(i % 2 ? "contract.pdf" : "single-bt.pdf"));
            QTest::qWait(i * 3);
        }
    }

    void printing()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath("print.pdf");
        const pdf::Document source(*m_context, toPath(sample("contract.pdf")));
        for (const PrintSize size : {PrintSize::Actual, PrintSize::Fit}) {
            QPrinter printer(QPrinter::HighResolution);
            printer.setOutputFormat(QPrinter::PdfFormat);
            printer.setOutputFileName(file);
            printer.setResolution(300);
            printer.setPageSize(QPageSize(QPageSize::A4));
            std::atomic<bool> cancelled = false;
            int done = 0;
            QVERIFY(printPages(printer, source, {.pages = {0, 1}, .size = size}, cancelled, [&](int n) { done = n; }));
            QCOMPARE(done, 2);
            const pdf::Document printed(*m_context, toPath(file));
            QCOMPARE(printed.pageCount(), 2);
            if (size != PrintSize::Actual)
                continue;
            // 実際の大きさで、元と同じ場所に印刷される
            const pdf::Image a = source.render(0, 72), b = printed.render(0, 72);
            QVERIFY(std::abs(a.width - b.width) <= 1 && std::abs(a.height - b.height) <= 1);
            long inkA = 0, matched = 0;
            for (int y = 1; y < std::min(a.height, b.height) - 1; ++y)
                for (int x = 1; x < std::min(a.width, b.width) - 1; ++x) {
                    if (a.rgb[(size_t(y) * a.width + x) * 3] > 120)
                        continue;
                    ++inkA;
                    bool touching = false;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                            touching |= b.rgb[(size_t(y + dy) * b.width + x + dx) * 3] < 170;
                    matched += touching;
                }
            QVERIFY(inkA > 200);
            QVERIFY2(matched > inkA * 97 / 100, qPrintable(QStringLiteral("%1 / %2").arg(matched).arg(inkA)));
        }
    }

    void printLayouts()
    {
        using Layout = PrintSetup::Layout;
        // 8 ページの小冊子：1 枚目の表は 8・1、裏は 2・7
        PrintSetup booklet{.pages = {0, 1, 2, 3, 4, 5, 6}, .layout = Layout::Booklet};
        const std::vector<PrintSheet> sheets = planSheets(booklet);
        QCOMPARE(sheets.size(), size_t(4));
        QCOMPARE(sheets[0][0].page, -1);
        QCOMPARE(sheets[0][1].page, 0);
        QCOMPARE(sheets[1][0].page, 1);
        QCOMPARE(sheets[1][1].page, 6);
        QCOMPARE(sheets[3][0].page, 3);
        QCOMPARE(sheets[3][1].page, 4);
        QVERIFY(sheets[0][0].cell.x() < sheets[0][1].cell.x());
        booklet.rightToLeft = true;
        QVERIFY(planSheets(booklet)[0][0].cell.x() > 0);

        QTemporaryDir folder;
        const QString file = folder.filePath("layout.pdf");
        const pdf::Document source(*m_context, toPath(sample("contract.pdf")));
        const std::atomic<bool> cancelled = false;
        const std::tuple<const char*, PrintSetup, int> cases[] = {
            {"many", {.pages = {0, 1, 0}, .layout = Layout::Many, .perSheet = 2, .frame = true}, 2},
            {"booklet", {.pages = {0, 1}, .layout = Layout::Booklet}, 2},
            {"poster", {.pages = {0}, .layout = Layout::Poster}, 4}};
        for (const auto& [name, setup, expected] : cases) {
            QPrinter printer(QPrinter::HighResolution);
            printer.setOutputFormat(QPrinter::PdfFormat);
            printer.setOutputFileName(file);
            printer.setResolution(150);
            printer.setPageSize(QPageSize(QPageSize::A4));
            QVERIFY(printPages(printer, source, setup, cancelled, [](int) {}));
            const pdf::Document printed(*m_context, toPath(file));
            QCOMPARE(printed.pageCount(), expected);
            const bool landscape = printed.pageSizes()[0].width > printed.pageSizes()[0].height;
            QCOMPARE(landscape, setup.layout != Layout::Poster);
            const pdf::Image image = printed.render(0, 60);
            const QString shots = qEnvironmentVariable("PAGISEAL_SHOTS");
            if (!shots.isEmpty())
                QImage(image.rgb.data(), image.width, image.height, image.width * 3, QImage::Format_RGB888).save(shots + "/print-" + name + ".png");
        }
    }

    void printDialogAndReading()
    {
        QCOMPARE(sentencesOf(QStringLiteral("これは\n一文です。次の文。\n\nHello\nworld")), QStringList({"これは一文です。", "次の文。", "Hello world"}));
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        StampLibrary stamps;
        QString opened;
        const ToolContext tools = toolsFor(window, stamps, &opened);
        whenDialog({}, [](QDialog* d) {
            d->findChildren<QComboBox*>()[1]->setCurrentIndex(1);
            QTest::qWait(200);
            shoot(*d, "print-dialog");
            d->reject();
        });
        printDocument(tools);

        // 範囲のコピー
        QApplication::clipboard()->clear();
        copyArea(tools);
        PageView* view = window.currentTab()->view();
        const auto at = [&](double x, double y) { return view->viewportPoint(0, {x, y}).toPoint(); };
        QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(80, 40));
        QTest::mouseMove(view->viewport(), at(150, 70));
        QTest::mouseMove(view->viewport(), at(260, 90));
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(260, 90));
        QTRY_VERIFY(!QApplication::clipboard()->image().isNull());
        QVERIFY(std::abs(QApplication::clipboard()->image().width() - 180 * 300 / 72) < 12);

        // 音の出ない検査用の音声で、最後のページまで読む
        if (!QTextToSpeech::availableEngines().contains("mock"))
            return;
        Reader reader;
        QCOMPARE(reader.start(window.currentTab(), "mock"), QString());
        QVERIFY(reader.isReading());
        QTRY_VERIFY_WITH_TIMEOUT(view->currentPage() == 1, 60000);
        reader.stop();
        QVERIFY(!reader.isReading());
    }

    // 大きな PDF の速さ（PAGISEAL_SHOTS の中の big.pdf）
    void bigDocument()
    {
        const QString file = qEnvironmentVariable("PAGISEAL_SHOTS") + "/big.pdf";
        if (qEnvironmentVariableIsEmpty("PAGISEAL_SHOTS") || !QFile::exists(file))
            QSKIP("big.pdf がありません");
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        QElapsedTimer timer;
        timer.start();
        window.openFile(file);
        waitComplete(window);
        qInfo("開いて最初のページが出るまで %lld ms（%d ページ）", timer.elapsed(), window.currentTab()->view()->pageCount());
        PageView* view = window.currentTab()->view();
        qint64 slowest = 0;
        for (int i = 0; i < 300; ++i) {
            timer.restart();
            view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum() * i / 300);
            QCoreApplication::processEvents();
            view->viewport()->repaint();
            slowest = std::max(slowest, timer.elapsed());
        }
        timer.restart();
        waitComplete(window);
        qInfo("スクロール 1 回で画面が止まった時間は最大 %lld ms、止めてから描き終わるまで %lld ms", slowest, timer.elapsed());
        QVERIFY(slowest < 100);
        timer.restart();
        auto* list = window.currentTab()->findChild<QListWidget*>();
        list->parentWidget()->findChild<QLineEdit*>()->setText(QStringLiteral("相殺"));
        const auto* status = window.currentTab()->findChild<QLabel*>("searchStatus");
        QTRY_VERIFY_WITH_TIMEOUT(list->count() > 0, 10000);
        qInfo("最初の結果まで %lld ms", timer.elapsed());
        QTRY_VERIFY_WITH_TIMEOUT(!status->text().contains('%'), 120000);
        qInfo("全ページの検索 %lld ms、%d 件", timer.elapsed(), list->count());
    }

    // 設定の画面を、ダークで開く
    void darkDialogs()
    {
        MainWindow window(*m_context);
        window.resize(1180, 820);
        window.show();
        window.openFile(sample("contract.pdf"));
        waitComplete(window);
        theme::apply(theme::Mode::Dark);
        StampLibrary stamps;
        QString opened;
        const ToolContext tools = toolsFor(window, stamps, &opened);
        const std::pair<const char*, void (*)(const ToolContext&)> dialogs[] = {
            {"print", printDocument}, {"sign", signPdf}, {"ocr", recognizeText}, {"convert", convertPdf}, {"redact", markTextForRedaction}, {"batch", processMany}};
        for (const auto& [name, run] : dialogs) {
            whenDialog(QStringLiteral("dark-") + name, [](QDialog* d) { d->reject(); });
            run(tools);
        }
        window.currentTab()->view()->editing()->setMode(EditMode::Content);
        waitComplete(window);
        shoot(window, "dark-content");
        theme::apply(theme::Mode::Light);
    }

    // 画面の画像だけを作る（PAGISEAL_SHOTS の中の sample.pdf）
    void screenshots()
    {
        const QString folder = qEnvironmentVariable("PAGISEAL_SHOTS");
        if (folder.isEmpty() || !QFile::exists(folder + "/sample.pdf"))
            QSKIP("PAGISEAL_SHOTS がありません");
        for (const auto mode : {theme::Mode::Light, theme::Mode::Dark}) {
            theme::apply(mode);
            QCoreApplication::processEvents();
            MainWindow window(*m_context);
            window.resize(1180, 820);
            window.show();
            window.openFile(folder + "/sample.pdf");
            waitComplete(window);
            window.currentTab()->view()->goToPage(2);
            waitComplete(window);
            QTest::qWait(400);
            shoot(window, mode == theme::Mode::Light ? "light" : "dark");

            // 何枚も開いたとき、どれを見ているかがひと目で分かるか
            QTemporaryDir copies;
            for (const QString& name : {QStringLiteral("会計報告 9月分"), QStringLiteral("2026年度 会場使用契約書（控え）"), QStringLiteral("名簿")}) {
                const QString file = copies.filePath(name + ".pdf");
                QVERIFY(QFile::copy(folder + "/sample.pdf", file));
                window.openFile(file);
                waitComplete(window);
            }
            window.findChild<DocumentTabs*>()->setCurrentIndex(1);
            waitComplete(window);
            QTest::qWait(400);
            shoot(window, mode == theme::Mode::Light ? "tabs-light" : "tabs-dark");
            window.resize(900, 600); // 入りきらないとき
            QTest::qWait(400);
            shoot(window, mode == theme::Mode::Light ? "tabs-narrow-light" : "tabs-narrow-dark");
        }
        theme::apply(theme::Mode::Light);
    }

    // 使い方ガイドの画像を作る（scripts/windows/build-manual.ps1 -Images）。見本の書類だけを写す
    void guideImages()
    {
        const QString guide = qEnvironmentVariable("PAGISEAL_GUIDE");
        if (guide.isEmpty())
            QSKIP("PAGISEAL_GUIDE がありません");
        using Labels = QList<std::pair<QPoint, int>>;
        // crop は画面の論理画素。labels は、その場所に番号の丸を重ねる
        const auto keep = [&](QWidget& widget, const QString& name, QRect crop = {}, const Labels& labels = {}) {
            QPixmap picture = widget.grab();
            const double ratio = picture.devicePixelRatio();
            {
                QPainter p(&picture);
                p.setRenderHint(QPainter::Antialiasing);
                QFont font(QStringLiteral("BIZ UDGothic"));
                font.setPixelSize(17);
                font.setBold(true);
                p.setFont(font);
                for (const auto& [at, number] : labels) {
                    const QRect circle(at - QPoint(14, 14), QSize(28, 28));
                    p.setPen(QPen(Qt::white, 2));
                    p.setBrush(QColor(0xD0311E));
                    p.drawEllipse(circle);
                    p.drawText(circle, Qt::AlignCenter, QString::number(number));
                }
            }
            if (crop.isValid())
                picture = picture.copy(QRectF(QPointF(crop.topLeft()) * ratio, QSizeF(crop.size()) * ratio).toRect());
            QVERIFY(picture.save(guide + "/images/" + name + ".png"));
        };
        const auto mm = [](double x, double y) { return QPointF(x, y) * 72 / 25.4; };
        QTemporaryDir folder;
        const QString file = folder.filePath(QStringLiteral("交流会のご案内.pdf")), old = folder.filePath(QStringLiteral("前の案内.pdf")), photo = folder.filePath(QStringLiteral("秋の庭.png"));
        QVERIFY(QFile::copy(guide + "/sample.pdf", file) && QFile::copy(guide + "/sample.pdf", old));
        {
            QImage picture(1200, 800, QImage::Format_RGB32);
            QPainter p(&picture);
            p.setRenderHint(QPainter::Antialiasing);
            QLinearGradient sky(0, 0, 0, 800);
            sky.setColorAt(0, QColor(0x7DB7E8));
            sky.setColorAt(1, QColor(0xFBE7C6));
            p.fillRect(picture.rect(), sky);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xFFF3D0));
            p.drawEllipse(QPoint(930, 190), 80, 80);
            p.setBrush(QColor(0xC7683A));
            p.drawPolygon(QPolygon({{0, 620}, {330, 290}, {700, 620}}));
            p.setBrush(QColor(0xA84F2B));
            p.drawPolygon(QPolygon({{400, 640}, {830, 360}, {1200, 640}}));
            p.setBrush(QColor(0x6E8B4E));
            p.drawRect(0, 600, 1200, 200);
            p.end();
            QVERIFY(picture.save(photo));
        }
        StampLibrary::setProfile({QStringLiteral("山田"), QStringLiteral("交流会係"), QStringLiteral("みほん文化センター")});
        MainWindow window(*m_context);
        window.resize(1260, 770);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        // 起動したとき
        auto* recent = window.findChild<RecentList*>();
        const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation), documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
                      downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        const QDateTime now = QDateTime::currentDateTime();
        recent->setFiles({{desktop + QStringLiteral("/交流会のご案内.pdf"), now.addSecs(-600)}, {documents + QStringLiteral("/会計/会計報告 9月分.pdf"), now.addDays(-1)},
                          {downloads + QStringLiteral("/会場の使い方.pdf"), now.addDays(-3)}, {documents + QStringLiteral("/名簿.pdf"), now.addDays(-8)}});
        QCoreApplication::processEvents();
        QTest::qWait(200);
        keep(window, "start");

        window.openFile(file);
        waitComplete(window);
        DocumentTab* tab = window.currentTab();
        PageView* view = tab->view();
        MarkLayer* marks = view->marks();
        auto* bar = window.findChild<MarkBar*>();
        const auto settle = [&] {
            waitComplete(window);
            QTRY_VERIFY(tab->thumbnails()->missing().empty());
            QTest::qWait(250);
        };
        const auto at = [&](int page, QPointF p) { return view->viewportPoint(page, p).toPoint(); };
        const auto click = [&](int page, QPointF p) { QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at(page, p)); };
        const auto drag = [&](int page, QPointF from, QPointF to) {
            QTest::mousePress(view->viewport(), Qt::LeftButton, {}, at(page, from));
            QTest::mouseMove(view->viewport(), at(page, (from + to) / 2));
            QTest::mouseMove(view->viewport(), at(page, to));
            QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, at(page, to));
            QTest::qWait(100);
        };
        const auto show = [&](int page, double top, double zoom) {
            view->setZoom(zoom);
            view->goToPage(page, top * 72 / 25.4);
            settle();
        };
        const auto act = [&](const QString& text) {
            for (QAction* a : window.findChildren<QAction*>())
                if (a->text() == text)
                    return a->trigger();
            QFAIL(qPrintable(text));
        };
        const auto shape = [&](const QString& name) {
            for (QToolButton* b : bar->panel()->findChildren<QToolButton*>())
                if (b->text() == name)
                    b->click();
        };
        const auto center = [&](QWidget* w) { return w->mapTo(&window, w->rect().center()); };

        // 画面の見方と、タブごとの道具
        show(0, 0, 0.9);
        auto* tabs = window.findChild<QTabBar*>("modeTabs");
        QWidget* tools = window.findChild<QStackedWidget*>("toolArea");
        QWidget* top = window.findChild<QWidget*>("topArea");
        window.setMode(MainWindow::Mode::Mark);
        settle();
        QWidget* panel = window.findChild<QWidget*>("sidePanel");
        const int topLine = top->mapTo(&window, QPoint()).y();
        keep(window, "screen", {}, {{{window.menuBar()->mapTo(&window, QPoint(window.menuBar()->width() * 3 / 4, 14))}, 1},
                                  {{center(top).x() * 2 - 24, topLine + 30}, 2}, {{tabs->mapTo(&window, QPoint(tabs->tabRect(6).right() + 24, 18))}, 3},
                                  {{tools->mapTo(&window, QPoint(tools->width() - 24, 30))}, 4}, {{tab->thumbnails()->mapTo(&window, QPoint(tab->thumbnails()->width() - 24, 160))}, 5},
                                  {center(view->viewport()) + QPoint(0, 60), 6}, {center(panel) + QPoint(60, 100), 7}, {{window.width() / 2, window.height() - 14}, 8}});
        const char* const names[] = {"view", "mark", "stamp", "content", "form", "pages", "protect"};
        for (int i = 0; i < 7; ++i) {
            window.setMode(MainWindow::Mode(i));
            settle();
            const int y = tabs->mapTo(&window, QPoint()).y();
            keep(window, QStringLiteral("tools-") + names[i], QRect(0, y, window.width(), tools->mapTo(&window, QPoint(0, tools->height())).y() - y));
        }

        // 探す
        window.setMode(MainWindow::Mode::View);
        tab->showSearch();
        auto* hits = tab->findChild<QListWidget*>();
        hits->parentWidget()->findChild<QLineEdit*>()->setText(QStringLiteral("交流会"));
        QTRY_VERIFY(hits->count() >= 3);
        settle();
        keep(window, "search");
        hits->parentWidget()->findChild<QLineEdit*>()->clear();
        tab->findChild<QTabWidget*>("sideTabs")->setCurrentIndex(0);

        // 縦書きの文字を入れる
        window.setMode(MainWindow::Mode::Mark);
        show(0, 205, 1);
        bar->tools()[int(Tool::Text)]->trigger();
        click(0, mm(60, 238));
        const auto typing = [&]() -> QPlainTextEdit* {
            for (auto* e : view->viewport()->findChildren<QPlainTextEdit*>())
                if (e->isVisible())
                    return e;
            return nullptr;
        };
        const auto format = [&]() -> TextFormatBar* {
            for (auto* b : window.findChildren<TextFormatBar*>())
                if (b->isVisible())
                    return b;
            return nullptr;
        };
        QVERIFY(typing() && format());
        format()->size()->setValue(16);
        typing()->insertPlainText(QStringLiteral("雨のときも開きます。"));
        QTest::qWait(200);
        keep(window, "typing-across");
        format()->writing()->findChildren<QToolButton*>().last()->click();
        typing()->setPlainText(QStringLiteral("雨のときも\n開きます。"));
        QTest::qWait(200);
        keep(window, "typing-down");
        emit format()->finished();
        settle();

        // 蛍光ペンと下線、ふせん
        show(0, 95, 1);
        bar->tools()[int(Tool::Highlight)]->trigger();
        std::vector<pdf::TextLine> lines;
        QCOMPARE(tab->perform([&](pdf::Document& d) { lines = pdf::listLines(d, 0); }), QString());
        const auto line = [&](const char* text) {
            for (const pdf::TextLine& l : lines)
                if (l.text.find(text) != std::string::npos)
                    return QRectF(QPointF(l.area.x0, l.area.y0), QPointF(l.area.x1, l.area.y1));
            return QRectF();
        };
        const QRectF date = line("午後1時30分"), deadline = line("申込書に書いて");
        QVERIFY(!date.isEmpty() && !deadline.isEmpty());
        const auto mark = [&](const QRectF& r) { drag(0, {r.left() + 2, r.center().y()}, {r.right() - 2, r.center().y()}); settle(); };
        mark(date);
        bar->tools()[int(Tool::Underline)]->trigger();
        mark(deadline);
        bar->tools()[int(Tool::Highlight)]->trigger();
        settle();
        keep(window, "marker");

        // 印を付ける
        show(1, 92, 1);
        bar->tools()[int(Tool::Sign)]->trigger();
        shape(QStringLiteral("レ点"));
        click(1, mm(30.2, 120.2));
        settle();
        click(1, mm(30.2, 132.2));
        settle();
        shape(QStringLiteral("丸"));
        QCOMPARE(marks->marksOn(1).size(), size_t(2));
        settle();
        keep(window, "signs");

        // 画像を貼る
        show(0, 170, 0.9);
        QVERIFY(view->dropPicture(photo, at(0, mm(132, 245))));
        QTRY_VERIFY(marks->selected());
        settle();
        keep(window, "picture");
        marks->clearSelection();

        // 印鑑
        window.setMode(MainWindow::Mode::Stamp);
        show(1, 185, 1);
        auto* stamps = window.findChild<StampPanel*>();
        stamps->choose("builtin-received");
        click(1, mm(167, 251));
        QTRY_VERIFY(marks->selected());
        settle();
        keep(window, "stamp");
        marks->clearSelection();
        {
            stamp::StampTemplate own = stamp::stampFromText(QStringLiteral("山田"), stamp::Shape::Circle);
            own.name = QStringLiteral("山田");
            StampEditor editor(own, {now, QStringLiteral("山田"), {}, {}, {}, 1}, &window);
            editor.show();
            QTest::qWait(200);
            keep(editor, "stamp-editor");
        }

        // 文字を直す
        window.setMode(MainWindow::Mode::Content);
        show(0, 60, 1);
        const QRectF cost = line("500円");
        click(0, cost.center());
        QTest::qWait(300);
        click(0, cost.center());
        QTRY_VERIFY(view->editing()->input());
        QTest::qWait(300);
        keep(window, "content");
        QTest::keyClick(view->editing()->input(), Qt::Key_Escape);

        // 入力欄を作る・入力する
        window.setMode(MainWindow::Mode::Form);
        show(1, 45, 1);
        tab->worker()->edit([=](pdf::Document& d) {
            const auto add = [&](const char* name, pdf::FieldType type, QPointF a, QPointF b) {
                pdf::Field f;
                f.name = name;
                f.type = type;
                f.area = {float(a.x()), float(a.y()), float(b.x()), float(b.y())};
                pdf::addField(d, 1, f, stamp::paintField);
            };
            add("お名前", pdf::FieldType::Text, mm(50, 65), mm(130, 73.5));
            add("連絡先", pdf::FieldType::Text, mm(50, 81), mm(130, 89.5));
        });
        QTRY_COMPARE(view->editing()->fieldsOn(1).size(), size_t(2));
        click(1, mm(80, 69));
        settle();
        keep(window, "form-design");
        window.setMode(MainWindow::Mode::View);
        show(1, 45, 1);
        click(1, mm(80, 69));
        QTRY_VERIFY(typing());
        typing()->insertPlainText(QStringLiteral("山田 太郎"));
        QTest::qWait(200);
        keep(window, "form-fill");
        QTest::keyClick(typing(), Qt::Key_Escape);

        // ページの整理
        window.setMode(MainWindow::Mode::Pages);
        show(0, 0, 0.6);
        tab->thumbnails()->selectPages({1});
        settle();
        keep(window, "pages");

        // 黒く塗りつぶして消す
        window.setMode(MainWindow::Mode::Protect);
        show(1, 45, 1);
        act(QStringLiteral("紙面を囲む"));
        drag(1, mm(48, 63), mm(132, 75));
        drag(1, mm(48, 79), mm(132, 91));
        settle();
        keep(window, "redact");
        QTest::keyClick(view, Qt::Key_Escape);

        // 設定の画面
        StampLibrary library;
        QString opened;
        const ToolContext context = toolsFor(window, library, &opened);
        const auto dialog = [&](const QString& name, const std::function<void(QDialog*)>& prepare = {}) {
            whenDialog({}, [=](QDialog* d) {
                if (prepare) {
                    prepare(d);
                    QTest::qWait(300);
                }
                keep(*d, name);
                d->reject();
            });
        };
        dialog("dialog-compress", [](QDialog* d) { d->findChild<QComboBox*>()->setCurrentIndex(2); });
        askCompression(&window);
        dialog("dialog-password");
        askProtection(&window);
        dialog("dialog-print", [](QDialog* d) { d->findChildren<QComboBox*>()[0]->setCurrentIndex(0); });
        printDocument(context);
        dialog("dialog-ocr");
        recognizeText(context);
        dialog("dialog-convert");
        convertPdf(context);
        dialog("dialog-batch");
        processMany(context);
        dialog("dialog-sign");
        signPdf(context);
        dialog("dialog-redact-search");
        markTextForRedaction(context);
        dialog("dialog-hidden");
        cleanHidden(context);
        const PageSample s{QImage(), tab->info()->sizes[0], 0, 3, QStringLiteral("交流会のご案内"), "1-3"};
        PageSample real = s;
        QCOMPARE(tab->perform([&](pdf::Document& d) {
            const pdf::Image raw = d.render(0, 60);
            real.image = QImage(raw.rgb.data(), raw.width, raw.height, raw.width * 3, QImage::Format_RGB888).copy();
        }), QString());
        dialog("dialog-numbers");
        askPageNumbers(&window, real);
        dialog("dialog-watermark");
        askWatermark(&window, real);
        {
            CombineDialog combine(*m_context, &window);
            combine.addFiles({file, photo, old});
            combine.show();
            QTest::qWait(200);
            keep(combine, "dialog-combine");
        }
        {
            pdf::Document d(*m_context, toPath(old));
            const auto found = findInLines(d, 0, QStringLiteral("500"), QStringLiteral("300"), true);
            QCOMPARE(replaceInLines(d, found), QStringList());
            d.saveAs(toPath(old));
        }
        dialog("dialog-toolbar");
        act(QStringLiteral("ボタンの並びと大きさを変える…"));
        dialog("dialog-compare");
        compareFiles(context, old, guide + "/sample.pdf", QStringLiteral("前の案内.pdf"), QStringLiteral("交流会のご案内.pdf"), {}, {});

        // スライドショー
        window.setMode(MainWindow::Mode::View);
        view->goToPage(0);
        settle();
        act(QStringLiteral("スライドショー"));
        QPointer<SlideShow> slides = window.findChild<SlideShow*>();
        QVERIFY(slides);
        QVERIFY(QTest::qWaitForWindowExposed(slides));
        QTRY_VERIFY(slides->isReady());
        QTest::qWait(300);
        {
            QPixmap picture = slides->grab();
            const QPixmap dot = SlideShow::laserPointer(picture.devicePixelRatio()).pixmap();
            QPainter p(&picture);
            p.drawPixmap(QPointF(picture.deviceIndependentSize().width() * 0.56, picture.deviceIndependentSize().height() * 0.41), dot);
            p.end();
            QVERIFY(picture.save(guide + "/images/slideshow.png"));
        }
        QTest::keyClick(slides, Qt::Key_Escape);

        // 明るい・暗い
        theme::apply(theme::Mode::Dark);
        settle();
        keep(window, "dark");
        theme::apply(theme::Mode::Light);
    }
};

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    setupApplication();
    QApplication::setOrganizationName("PagiSealTest" + qEnvironmentVariable("PAGISEAL_TEST_GROUP")); // 利用者の設定に触れない。分けて同時に動かすときは、組ごとに別にする
    AppTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "app_test.moc"
