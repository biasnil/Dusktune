#pragma once

#include <QColor>
#include <QObject>

#include <memory>

namespace dusktune {

// Followed live. Read from the registry value Windows keeps it in, so it needs no window to get messages.
class WindowsAccent : public QObject
{
    Q_OBJECT

public:
    explicit WindowsAccent(QObject* parent = nullptr);
    ~WindowsAccent() override;

    static bool isSupported(); // false except on Windows

    QColor color() const { return m_color; } // invalid if there's none

signals:
    void changed();

private:
    void read();

    struct Watch;
    std::unique_ptr<Watch> m_watch;
    QColor m_color;
};

}
