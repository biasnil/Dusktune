#pragma once

#include <QString>

#include <memory>

namespace dusktune {

// Any playable file as mono float samples at a chosen rate, for the analyzers. One per thread.
class MonoDecoder
{
public:
    MonoDecoder(const QString& path, int sampleRate);
    ~MonoDecoder();

    bool isOpen() const { return m_impl != nullptr; }
    double lengthSeconds() const; // 0 = unknown
    void seek(double seconds);
    size_t read(float* out, size_t frames); // fewer than asked for only at the end

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}
