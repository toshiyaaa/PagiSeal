#include "app/MainWindow.h"
#include "app/Setup.h"
#include "app/Theme.h"
#include "platform/SingleInstance.h"

#include <QApplication>
#include <QFileInfo>
#include <QMessageBox>
#include <QStyleHints>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QStringList files;
    for (const QString& file : QApplication::arguments().mid(1))
        if (!file.startsWith('-'))
            files << QFileInfo(file).absoluteFilePath();
    // もう動いていれば、そちらのタブで開く
    const pagiseal::app::SingleInstance instance(QStringLiteral("PagiSeal"));
    if (!instance.isFirst() && instance.send(files))
        return 0;
    pagiseal::app::setupApplication();
    try {
        pagiseal::pdf::Context context;
        context.setJapaneseFontFolder(pagiseal::app::fontFolder());
        pagiseal::app::theme::apply(pagiseal::app::theme::savedMode());
        // OS の明暗が変わったら、画面も合わせる
        QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, &app, [] {
            if (pagiseal::app::theme::savedMode() == pagiseal::app::theme::Mode::System)
                pagiseal::app::theme::apply(pagiseal::app::theme::Mode::System);
        });
        using pagiseal::app::MainWindow;
        auto* window = new MainWindow(context);
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->show();
        for (const QString& file : files)
            window->openFile(file);
        QMetaObject::invokeMethod(window, &MainWindow::offerRecovery, Qt::QueuedConnection);
        QObject::connect(&instance, &pagiseal::app::SingleInstance::received, &app, [](const QStringList& more) {
            if (MainWindow* latest = MainWindow::latest())
                latest->bringToFront();
            MainWindow::openLater(more);
        });
        const int code = QApplication::exec();
        // context を使っているウィンドウを、先に片付ける
        while (!MainWindow::all().isEmpty())
            delete MainWindow::all().first();
        return code;
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, "PagiSeal", QString::fromUtf8(e.what()));
        return 1;
    }
}
