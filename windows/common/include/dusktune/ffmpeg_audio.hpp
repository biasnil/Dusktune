#pragma once

#include <QString>

#include "miniaudio.h"

#include <atomic>
#include <memory>

namespace dusktune {

// AAC, OGG and Opus as a miniaudio data source, since miniaudio itself only decodes MP3, FLAC and WAV.

// By extension.
bool IsFfmpegAudioFile(const QString& path);

// For files with no length written in them (raw .aac, some .ogg): reads the whole file, undecoded. 0 = unreadable.
double PacketSeconds(const QString& path);

// An http(s) address: an internet radio stream (Icecast/SHOUTcast or HLS).
bool IsStreamUrl(const QString& path);

// Mono or stereo float samples at the file's own rate; null if it can't be opened. A URL is live: no length, no
// seeking, and connecting blocks. `startSeconds` is for addresses that aren't live. `cancelled` ends all network reads.
ma_data_source* OpenFfmpegAudio(const QString& path, double startSeconds = 0.0,
                                std::shared_ptr<std::atomic<bool>> cancelled = nullptr);
void CloseFfmpegAudio(ma_data_source* source); // only after the sound using it is uninitialized; null is fine

bool IsFfmpegLive(const ma_data_source* source); // null (not an FFmpeg source) -> false
QString FfmpegStreamTitle(const ma_data_source* source); // the ICY StreamTitle, if the station sends one

}
