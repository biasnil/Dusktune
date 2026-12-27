#include "dusktune/sync/sync_service.hpp"

namespace dusktune::sync {

SyncService::SyncService() : m_store(std::make_shared<SyncStore>())
{
    qRegisterMetaType<Peer>();
    qRegisterMetaType<LinkState>();
    qRegisterMetaType<PairingCode>();
    qRegisterMetaType<Plan>();
    qRegisterMetaType<Progress>();
    qRegisterMetaType<SyncPhase>();
    qRegisterMetaType<SyncResult>();
    qRegisterMetaType<Channel>();
    qRegisterMetaType<OtherApp>();
    qRegisterMetaType<QVector<PlaylistData>>();

    m_link = new SyncLink(m_store);
    m_engine = new SyncEngine(m_store, m_link);
    m_link->moveToThread(&m_thread);
    m_engine->moveToThread(&m_thread);
    // Deleted on their own thread, the engine first because it uses the link.
    QObject::connect(&m_thread, &QThread::finished, m_engine, [engine = m_engine, link = m_link]() {
        delete engine;
        delete link;
    }, Qt::DirectConnection);
    m_thread.setObjectName(QStringLiteral("Sync"));
    m_thread.start();
}

SyncService::~SyncService()
{
    m_link->stop();
    m_thread.quit();
    m_thread.wait();
}

}
