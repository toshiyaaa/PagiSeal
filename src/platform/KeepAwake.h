#pragma once

namespace pagiseal::app {

// 生きている間、画面が消えたり PC が眠ったりしないようにする。作ったスレッドで消すこと
class KeepAwake {
public:
    KeepAwake();
    ~KeepAwake();
    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;
};

} // namespace pagiseal::app
