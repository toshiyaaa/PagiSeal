#include "app/BackgroundTask.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QMessageBox>
#include <QProgressDialog>

#include <atomic>
#include <thread>

namespace pagiseal::app {

namespace {

class Progress : public TaskProgress {
public:
    explicit Progress(QProgressDialog* dialog) : m_dialog(dialog) {}
    bool step(int done) override
    {
        QMetaObject::invokeMethod(m_dialog, [d = m_dialog, done] { d->setValue(done); }, Qt::QueuedConnection);
        return !stopped;
    }
    bool cancelled() const override { return stopped; }
    std::atomic<bool> stopped = false;

private:
    QProgressDialog* m_dialog;
};

} // namespace

bool runInBackground(QWidget* parent, const pdf::Context& context, const QString& title, const QString& label, int steps,
                     const std::function<void(pdf::Context&, TaskProgress&)>& task)
{
    QProgressDialog dialog(label, QCoreApplication::translate("BackgroundTask", "中止"), 0, steps, parent);
    dialog.setWindowTitle(title);
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setMinimumDuration(300);
    dialog.setAutoClose(false);
    dialog.setAutoReset(false);
    dialog.setValue(0);
    Progress progress(&dialog);
    QObject::connect(&dialog, &QProgressDialog::canceled, &dialog, [&] { progress.stopped = true; });

    const std::unique_ptr<pdf::Context> own = context.clone();
    QString error;
    bool failed = false;
    QEventLoop loop;
    std::thread thread([&] {
        try {
            task(*own, progress);
        } catch (const std::exception& e) {
            failed = true;
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    });
    loop.exec();
    thread.join();
    const bool stopped = progress.stopped;
    dialog.close();
    if (failed && !stopped)
        QMessageBox::warning(parent, title, error);
    return !failed && !stopped;
}

} // namespace pagiseal::app
