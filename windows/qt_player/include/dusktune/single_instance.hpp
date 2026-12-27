#pragma once

#include <QObject>

class QLocalServer;

namespace dusktune {

// Two at once would write the same settings, queue and library.
// A second start brings the first one's window back, and ends.
class SingleInstance : public QObject
{
    Q_OBJECT

public:
    enum class Start { First, HandedOver, NoAnswer };

    explicit SingleInstance(QObject* parent = nullptr);
    ~SingleInstance() override;

    Start start(); // waits while a Dusktune that is closing finishes saving

signals:
    void showRequested(); // Dusktune was started again

private:
    bool claim();
    bool callFirst();
    void listen();

    QString m_name;
    QLocalServer* m_server = nullptr;
    void* m_mutex = nullptr;
};

}
