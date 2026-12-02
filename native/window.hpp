#pragma once

#include <QMainWindow>

#include <memory>

namespace launcher {

class Window : public QMainWindow
{
public:
    explicit Window(const QString& directory);
    ~Window() override;

    bool versionCheckEnabled() const;

protected:
    void closeEvent(QCloseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace launcher
