#pragma once

#include "core/pdf/Context.h"

#include <QString>

#include <functional>

class QWidget;

namespace pagiseal::app {

// 時間のかかる処理の、進み具合と中止
class TaskProgress {
public:
    virtual ~TaskProgress() = default;
    virtual bool step(int done) = 0; // 中止されていたら false
    virtual bool cancelled() const = 0;
};

// 裏のスレッドで task を動かし、終わるまで進み具合の画面を出す。
// 失敗したら理由を知らせて false。中止したときも false
bool runInBackground(QWidget* parent, const pdf::Context& context, const QString& title, const QString& label, int steps,
                     const std::function<void(pdf::Context&, TaskProgress&)>& task);

} // namespace pagiseal::app
