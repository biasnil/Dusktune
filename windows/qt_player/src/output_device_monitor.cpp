#include "dusktune/output_device_monitor.hpp"

#ifdef Q_OS_WIN

#include "dusktune/warnings.hpp"

#include <initguid.h> // defines the property keys below (selectany: no clashes)

#include <windows.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <propidl.h>

#include <atomic>
#include <mutex>

namespace dusktune {

namespace {

QString ReadString(IPropertyStore* store, const PROPERTYKEY& key)
{
    PROPVARIANT value;
    PropVariantInit(&value);
    QString text;
    if (SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
    {
        text = QString::fromWCharArray(value.pwszVal);
    }
    PropVariantClear(&value);
    return text;
}

int ReadNumber(IPropertyStore* store, const PROPERTYKEY& key, int fallback)
{
    PROPVARIANT value;
    PropVariantInit(&value);
    int number = fallback;
    if (SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_UI4)
    {
        number = static_cast<int>(value.ulVal);
    }
    PropVariantClear(&value);
    return number;
}

std::optional<OutputDevice> DefaultOutput(IMMDeviceEnumerator* devices)
{
    std::optional<OutputDevice> output;
    IMMDevice* device = nullptr;
    // eConsole is the role miniaudio opens.
    if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)))
    {
        return output;
    }
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)))
    {
        const int unknown = UnknownFormFactor;
        output = OutputDevice{ClassifyOutput(ReadNumber(store, PKEY_AudioEndpoint_FormFactor, unknown),
                                             ReadString(store, PKEY_Device_EnumeratorName)),
                              CleanOutputName(ReadString(store, PKEY_Device_FriendlyName))};
        store->Release();
    }
    device->Release();
    return output;
}

// Windows calls this on a thread of its own; it only queues a refresh() on the Qt thread.
class DeviceListener final : public IMMNotificationClient
{
public:
    explicit DeviceListener(OutputDeviceMonitor* owner) : m_owner(owner) {}

    void detach()
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_owner = nullptr;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient))
        {
            *object = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG refs = --m_refs;
        if (refs == 0)
        {
            delete this;
        }
        return refs;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eConsole)
        {
            queueRefresh();
        }
        return S_OK;
    }
    // Some sound cards turn one device from "Speakers" into "Headphones" when something is plugged in:
    // only its properties change.
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override
    {
        if (IsEqualPropertyKey(key, PKEY_AudioEndpoint_FormFactor) || IsEqualPropertyKey(key, PKEY_Device_FriendlyName)
            || IsEqualPropertyKey(key, PKEY_Device_DeviceDesc))
        {
            queueRefresh();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override
    {
        queueRefresh();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }

private:
    void queueRefresh()
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_owner)
        {
            QMetaObject::invokeMethod(m_owner, &OutputDeviceMonitor::refresh, Qt::QueuedConnection);
        }
    }

    std::mutex m_mutex;
    OutputDeviceMonitor* m_owner;
    std::atomic<ULONG> m_refs{1};
};

}

struct OutputDeviceMonitor::Native
{
    bool comStarted = false;
    IMMDeviceEnumerator* devices = nullptr;
    DeviceListener* listener = nullptr;
};

OutputDeviceMonitor::OutputDeviceMonitor(QObject* parent) : QObject(parent), m_native(new Native)
{
    m_native->comStarted = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(&m_native->devices))))
    {
        m_native->devices = nullptr;
        ErrorReporter::logOnly("Output devices can't be listed -- no separate EQ for each device");
        return;
    }
    m_native->listener = new DeviceListener(this);
    if (FAILED(m_native->devices->RegisterEndpointNotificationCallback(m_native->listener)))
    {
        ErrorReporter::logOnly("Windows won't report output device changes");
    }
    m_device = DefaultOutput(m_native->devices);
}

OutputDeviceMonitor::~OutputDeviceMonitor()
{
    if (m_native->listener)
    {
        m_native->listener->detach();
        m_native->devices->UnregisterEndpointNotificationCallback(m_native->listener);
        m_native->listener->Release();
    }
    if (m_native->devices)
    {
        m_native->devices->Release();
    }
    if (m_native->comStarted)
    {
        CoUninitialize();
    }
    delete m_native;
}

void OutputDeviceMonitor::refresh()
{
    if (!m_native->devices)
    {
        return;
    }
    const std::optional<OutputDevice> now = DefaultOutput(m_native->devices);
    if (now != m_device)
    {
        m_device = now;
        emit changed();
    }
    emit refreshed();
}

}

#else

namespace dusktune {

struct OutputDeviceMonitor::Native
{
};

OutputDeviceMonitor::OutputDeviceMonitor(QObject* parent) : QObject(parent) {}
OutputDeviceMonitor::~OutputDeviceMonitor() = default;
void OutputDeviceMonitor::refresh() {}

}

#endif
