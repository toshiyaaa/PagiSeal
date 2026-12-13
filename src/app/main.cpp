#include "app/MainWindow.h"
#include "app/Setup.h"
#include "app/Theme.h"

#include <QApplication>
#include <QMessageBox>
#include <QStyleHints>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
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
        pagiseal::app::MainWindow window(context);
        window.show();
        for (const QString& file : QApplication::arguments().mid(1))
            if (!file.startsWith('-'))
                window.openFile(file);
        QMetaObject::invokeMethod(&window, &pagiseal::app::MainWindow::offerRecovery, Qt::QueuedConnection);
        return QApplication::exec();
    } catch (const std::exception& e) {
        QMessageBox::critical(nullptr, "PagiSeal", QString::fromUtf8(e.what()));
        return 1;
    }
}
