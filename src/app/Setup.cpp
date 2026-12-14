#include "app/Setup.h"

#include "app/DocumentWorker.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QFontDatabase>
#include <QIcon>
#include <QImage>
#include <QLibraryInfo>
#include <QLocale>
#include <QMimeData>
#include <QTimer>
#include <QTranslator>

namespace pagiseal::app {

static void loadFonts();

void setupApplication()
{
    QApplication::setOrganizationName("PagiSeal");
    QApplication::setApplicationName("PagiSeal");
    QApplication::setApplicationVersion(PAGISEAL_VERSION);
    QApplication::setDesktopFileName(PAGISEAL_APP_ID);
    // 小さい寸法は専用の絵にしてあるので、SVG を縮めずに寸法ごとの画像を渡す
    QIcon icon;
    for (int size : {16, 20, 24, 32, 40, 48, 64, 128, 256})
        icon.addFile(QStringLiteral(":/app/pagiseal_%1.png").arg(size));
    QApplication::setWindowIcon(icon);

    // 画面は日本語だけ。標準のボタン（OK、キャンセルなど）と日付も、OS の言語に関係なく日本語にする
    QLocale::setDefault(QLocale(QLocale::Japanese, QLocale::Japan));
    auto* translator = new QTranslator(qApp);
    // Windows の配布用フォルダでは、qtbase_ja が qt_ja に入っている
    for (const QString& folder : {QLibraryInfo::path(QLibraryInfo::TranslationsPath), QApplication::applicationDirPath() + "/translations"})
        if (translator->load("qtbase_ja", folder) || translator->load("qt_ja", folder)) {
            QApplication::installTranslator(translator);
            break;
        }
    loadFonts();
}

// 同梱のフォントを、印鑑と書き込みで使えるようにする。
// PC に日本語のフォントがないときは、画面の文字にも使う
static void loadFonts()
{
    const bool needed = QFontDatabase::families(QFontDatabase::Japanese).isEmpty();
    const QDir folder(QString::fromStdU16String(fontFolder().u16string()));
    for (const QString& name : folder.entryList({"*.ttf"}, QDir::Files, QDir::Name))
        QFontDatabase::addApplicationFont(folder.filePath(name));
    if (needed) {
        const QString proportional = QStringLiteral("BIZ UDPGothic");
        QApplication::setFont(QFont(QFontDatabase::hasFamily(proportional) ? proportional : QStringLiteral("BIZ UDGothic"), QApplication::font().pointSize()));
        return;
    }
    // 画面の文字は、入っているもののうち、太さがあって読みやすいものを使う
    const QStringList installed = QFontDatabase::families();
    for (const QString& family : {QStringLiteral("BIZ UDPGothic"), QStringLiteral("BIZ UDPゴシック"), QStringLiteral("Meiryo"), QStringLiteral("メイリオ")})
        if (installed.contains(family)) {
            QApplication::setFont(QFont(family, QApplication::font().pointSize()));
            return;
        }
}

QString guideFile()
{
    for (const QString& file : {QApplication::applicationDirPath() + QStringLiteral("/manual/使い方ガイド.pdf"),
                                QApplication::applicationDirPath() + QStringLiteral("/../share/pagiseal/manual/使い方ガイド.pdf"), QStringLiteral(PAGISEAL_GUIDE_SOURCE)})
        if (QFileInfo(file).isFile())
            return QFileInfo(file).absoluteFilePath();
    return {};
}

std::filesystem::path fontFolder()
{
    const QString here = QApplication::applicationDirPath();
    for (const QString& folder : {here + "/fonts", here + "/../share/pagiseal/fonts", QStringLiteral(PAGISEAL_FONT_SOURCE)})
        if (QDir(folder).exists("BIZUDGothic-Regular.ttf"))
            return toPath(QDir(folder).absolutePath());
    return {};
}

bool copyToClipboard(const std::function<QMimeData*()>& make)
{
    QClipboard* board = QApplication::clipboard();
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (attempt > 0) {
            // 使用中のアプリは、こちらがデータを渡すのを待っていることがある。処理を止めずに待つ
            QEventLoop wait;
            QTimer::singleShot(50, &wait, &QEventLoop::quit);
            wait.exec(QEventLoop::ExcludeUserInputEvents);
        }
        board->setMimeData(make());
        if (QApplication::platformName() != "windows" || board->ownsClipboard())
            return true;
    }
    return false;
}

bool copyToClipboard(const QString& text)
{
    return copyToClipboard([&] {
        auto* data = new QMimeData;
        data->setText(text);
        return data;
    });
}

bool copyToClipboard(const QImage& image)
{
    return copyToClipboard([&] {
        auto* data = new QMimeData;
        data->setImageData(image);
        return data;
    });
}

} // namespace pagiseal::app
