#pragma once

#include <QThread>

#include <memory>

#include "dusktune/sync/sync_engine.hpp"
#include "dusktune/sync/sync_link.hpp"
#include "dusktune/sync/sync_store.hpp"

namespace dusktune::sync {

// Owns Sync's network thread and what lives on it. Make and destroy it on the UI thread.
class SyncService
{
public:
    SyncService();
    ~SyncService(); // closes the connection and stops the thread

    SyncStore& store() { return *m_store; }
    SyncLink* link() { return m_link; }
    SyncEngine* engine() { return m_engine; }

private:
    std::shared_ptr<SyncStore> m_store;
    QThread m_thread;
    SyncLink* m_link = nullptr;
    SyncEngine* m_engine = nullptr;
};

}
