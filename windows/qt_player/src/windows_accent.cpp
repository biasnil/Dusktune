#include "dusktune/windows_accent.hpp"

#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#include <windows.h>
#endif

namespace dusktune {

#ifdef Q_OS_WIN

struct WindowsAccent::Watch
{
    HKEY key = nullptr;
    HANDLE event = nullptr;
    std::unique_ptr<QWinEventNotifier> notifier;

    // One notification per call; it has to be asked for again after each.
    void arm() const
    {
        RegNotifyChangeKeyValue(key, FALSE, REG_NOTIFY_CHANGE_LAST_SET, event, TRUE);
    }

    ~Watch()
    {
        notifier.reset(); // before the event it waits on
        if (key)
        {
            RegCloseKey(key);
        }
        if (event)
        {
            CloseHandle(event);
        }
    }
};

WindowsAccent::WindowsAccent(QObject* parent) : QObject(parent), m_watch(std::make_unique<Watch>())
{
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", 0, KEY_QUERY_VALUE | KEY_NOTIFY,
                      &m_watch->key) != ERROR_SUCCESS)
    {
        m_watch->key = nullptr;
        return;
    }
    m_watch->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (m_watch->event)
    {
        m_watch->notifier = std::make_unique<QWinEventNotifier>(m_watch->event);
        connect(m_watch->notifier.get(), &QWinEventNotifier::activated, this, [this]() {
            m_watch->arm(); // before reading, so a change in between isn't missed
            const QColor before = m_color;
            read();
            if (m_color != before)
            {
                emit changed();
            }
        });
        m_watch->arm();
    }
    read();
}

void WindowsAccent::read()
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(m_watch->key, nullptr, L"AccentColor", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
    {
        m_color = QColor(value & 0xFF, (value >> 8) & 0xFF, (value >> 16) & 0xFF); // stored as ABGR
    }
    else
    {
        m_color = QColor();
    }
}

bool WindowsAccent::isSupported()
{
    return true;
}

#else

struct WindowsAccent::Watch
{
};

WindowsAccent::WindowsAccent(QObject* parent) : QObject(parent)
{
}

void WindowsAccent::read()
{
}

bool WindowsAccent::isSupported()
{
    return false;
}

#endif

WindowsAccent::~WindowsAccent() = default;

}
