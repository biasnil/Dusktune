cmake_minimum_required(VERSION 3.15)
# The app's version: shown in About, sent in the User-Agent, and compared with GitHub's release tags ("1.4.0").
project(dusktune VERSION 1.4.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# On Windows Qt comes from MSYS2's ucrt64; elsewhere from the default search paths.
if(WIN32 AND EXISTS "C:/msys64/ucrt64")
    set(CMAKE_PREFIX_PATH "C:/msys64/ucrt64" ${CMAKE_PREFIX_PATH})
endif()
find_package(Qt6 COMPONENTS Widgets Network Multimedia MultimediaWidgets Svg REQUIRED)

# TagLib only ships a pkg-config file, not a CMake package.
find_package(PkgConfig REQUIRED)
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)
# FFmpeg decodes AAC, OGG and Opus. Qt Multimedia ships these DLLs too.
# On Windows: pacman -S mingw-w64-ucrt-x86_64-ffmpeg
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswresample libavutil)

# ONNX Runtime runs the genre model. On Windows: pacman -S mingw-w64-ucrt-x86_64-onnxruntime
find_package(onnxruntime REQUIRED)

# Sync: OpenSSL makes the certificate (Qt can only use one), ZXing draws and reads QR codes.
# On Windows: pacman -S mingw-w64-ucrt-x86_64-zxing-cpp
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(ZXing REQUIRED)

# The 16 MB model is too big for AUTORCC's generated C++, so it goes straight into an object file.
qt_add_big_resources(MODEL_RESOURCES resources/models.qrc)

add_executable(dusktune WIN32
    common/src/main.cpp
    common/src/track_info.cpp
    common/src/audio_engine.cpp
    common/src/audio_effects.cpp
    common/src/limiter.cpp
    common/src/sound_effects.cpp
    common/src/karaoke.cpp
    common/src/pitch_shifter.cpp
    common/src/playback_queue.cpp
    common/src/warnings.cpp
    common/src/discord_presence.cpp
    common/src/secret_store.cpp
    common/src/song_analysis.cpp
    common/src/app_info.cpp
    common/src/carry_over.cpp
    common/src/translations.cpp
    common/src/update_checker.cpp
    common/src/m3u.cpp
    common/src/visualizer_tap.cpp
    common/src/genre.cpp
    common/src/headphone_correction.cpp
    common/src/ffmpeg_audio.cpp
    common/src/pause_skipper.cpp
    common/src/song_edges.cpp
    common/src/audio_formats.cpp
    common/src/mono_decoder.cpp
    common/src/audio_edit.cpp
    common/src/edit_preview.cpp
    common/src/sync/sync_match.cpp
    common/src/sync/sync_wire.cpp
    common/src/sync/sync_store.cpp
    common/src/sync/sync_folder.cpp
    common/src/sync/sync_files.cpp
    common/src/sync/sync_link.cpp
    common/src/sync/sync_engine.cpp
    common/src/sync/sync_service.cpp

    qt_player/src/track_metadata.cpp
    qt_player/src/track_metadata_tags.cpp
    qt_player/src/lyrics_provider.cpp
    qt_player/src/cover_art_writer.cpp
    qt_player/src/music_library.cpp
    qt_player/src/wallpaper_library.cpp
    qt_player/src/player_window.cpp
    qt_player/src/window/windows_integration.cpp
    qt_player/src/window/pages.cpp
    qt_player/src/window/sidebar.cpp
    qt_player/src/window/player_bar.cpp
    qt_player/src/window/now_playing.cpp
    qt_player/src/window/appearance.cpp
    qt_player/src/window/tracks_page.cpp
    qt_player/src/window/track_menus.cpp
    qt_player/src/window/albums_artists.cpp
    qt_player/src/window/folders.cpp
    qt_player/src/window/playlists.cpp
    qt_player/src/window/podcasts.cpp
    qt_player/src/window/online.cpp
    qt_player/src/window/tagging.cpp
    qt_player/src/window/lyrics.cpp
    qt_player/src/window/visualizer_wallpaper.cpp
    qt_player/src/window/queue.cpp
    qt_player/src/window/playback.cpp
    qt_player/src/window/crossfade.cpp
    qt_player/src/window/sound_page.cpp
    qt_player/src/window/settings_page.cpp
    qt_player/src/window/language_about.cpp
    qt_player/src/window/settings_storage.cpp
    qt_player/src/window/window_parts.cpp
    qt_player/src/skip_silence.cpp
    qt_player/src/theme.cpp
    qt_player/src/app_files.cpp
    qt_player/src/single_instance.cpp
    qt_player/include/dusktune/single_instance.hpp
    qt_player/src/song_data.cpp
    qt_player/src/smart_playlists.cpp
    qt_player/src/duplicate_finder.cpp
    qt_player/src/headphone_profiles.cpp
    qt_player/src/podcasts.cpp
    qt_player/src/visualizer_media.cpp
    qt_player/src/widgets/toggle_switch.cpp
    qt_player/src/widgets/up_next_panel.cpp
    qt_player/src/dialogs/duplicates_dialog.cpp
    qt_player/src/widgets/clickable_widget.cpp
    qt_player/src/widgets/click_seek_slider.cpp
    qt_player/src/widgets/headphone_section.cpp
    qt_player/src/widgets/single_page_stacked_widget.cpp
    qt_player/src/widgets/video_background_widget.cpp
    qt_player/src/dialogs/track_list_dialog.cpp
    qt_player/src/dialogs/create_playlist_dialog.cpp
    qt_player/src/dialogs/headphone_picker_dialog.cpp
    qt_player/src/dialogs/playlist_edit_dialog.cpp
    qt_player/src/dialogs/musicbrainz_result_dialog.cpp
    qt_player/src/dialogs/manual_tag_dialog.cpp
    qt_player/src/dialogs/wallpaper_track_picker_dialog.cpp
    qt_player/src/dialogs/text_page_dialog.cpp
    qt_player/src/dialogs/smart_playlist_dialog.cpp
    qt_player/src/dialogs/visualizer_media_dialog.cpp
    qt_player/src/widgets/visualizer_widget.cpp
    qt_player/src/widgets/visualizer_style_grid.cpp
    qt_player/src/widgets/card_list_widget.cpp
    qt_player/src/widgets/settings_card.cpp
    qt_player/src/limiter_settings.cpp
    qt_player/src/widgets/sound_effects_panel.cpp
    qt_player/src/widgets/karaoke_card.cpp
    qt_player/src/widgets/accent_settings.cpp
    qt_player/src/dialogs/color_picker_dialog.cpp
    qt_player/src/accents.cpp
    qt_player/src/windows_accent.cpp
    qt_player/src/widgets/library_views.cpp
    qt_player/src/widgets/tracks_table.cpp
    qt_player/src/widgets/online_views.cpp
    qt_player/src/media_mux.cpp
    qt_player/src/radio_page.cpp
    qt_player/src/podcast_directory.cpp
    qt_player/src/audiobooks_page.cpp
    qt_player/src/audiobooks.cpp
    qt_player/src/player_audiobooks.cpp
    qt_player/src/dialogs/audiobook_dialog.cpp
    qt_player/src/link_download.cpp
    qt_player/src/yt_dlp.cpp
    qt_player/src/title_cleaner.cpp
    qt_player/src/title_rules.cpp
    qt_player/src/artist_table.cpp
    qt_player/src/link_preview.cpp
    qt_player/src/stream_sound.cpp
    qt_player/src/online_lookup.cpp
    qt_player/src/dialogs/missing_covers_dialog.cpp
    qt_player/src/lyrics_editing.cpp
    qt_player/src/widgets/edit_waveform.cpp
    qt_player/src/dialogs/song_editor_dialog.cpp
    qt_player/src/windows_integration.cpp
    qt_player/src/device_sound.cpp
    qt_player/src/device_sound_controller.cpp
    qt_player/src/output_device_monitor.cpp
    qt_player/src/sync/sync_page.cpp
    qt_player/src/sync/sync_dialog.cpp
    qt_player/src/sync/sync_plan_list.cpp
    qt_player/src/sync/sync_pairing_dialog.cpp
    qt_player/src/sync/sync_camera.cpp
    qt_player/src/sync/sync_texts.cpp
    qt_player/src/sync/player_sync_library.cpp
    qt_player/src/sync/player_sync.cpp
    qt_player/src/sync/sync_player.cpp
    qt_player/src/sync/sync_cover.cpp

    # Headers with Q_OBJECT must be listed: AUTOMOC doesn't find all of them through includes.
    qt_player/include/dusktune/player_window.hpp
    common/include/dusktune/discord_presence.hpp
    qt_player/include/dusktune/widgets/clickable_widget.hpp
    qt_player/include/dusktune/widgets/click_seek_slider.hpp
    qt_player/include/dusktune/widgets/headphone_section.hpp
    qt_player/include/dusktune/widgets/single_page_stacked_widget.hpp
    qt_player/include/dusktune/widgets/video_background_widget.hpp
    qt_player/include/dusktune/dialogs/track_list_dialog.hpp
    qt_player/include/dusktune/dialogs/create_playlist_dialog.hpp
    qt_player/include/dusktune/dialogs/headphone_picker_dialog.hpp
    qt_player/include/dusktune/dialogs/playlist_edit_dialog.hpp
    qt_player/include/dusktune/dialogs/musicbrainz_result_dialog.hpp
    qt_player/include/dusktune/dialogs/manual_tag_dialog.hpp
    qt_player/include/dusktune/dialogs/wallpaper_track_picker_dialog.hpp
    qt_player/include/dusktune/dialogs/duplicates_dialog.hpp
    qt_player/include/dusktune/song_data.hpp
    qt_player/include/dusktune/widgets/up_next_panel.hpp
    common/include/dusktune/update_checker.hpp
    qt_player/include/dusktune/widgets/visualizer_widget.hpp
    qt_player/include/dusktune/widgets/visualizer_style_grid.hpp
    qt_player/include/dusktune/theme.hpp
    qt_player/include/dusktune/windows_accent.hpp
    qt_player/include/dusktune/widgets/accent_settings.hpp
    qt_player/include/dusktune/dialogs/color_picker_dialog.hpp
    qt_player/include/dusktune/widgets/library_views.hpp
    qt_player/include/dusktune/widgets/tracks_table.hpp
    qt_player/include/dusktune/widgets/online_views.hpp
    qt_player/include/dusktune/widgets/sound_effects_panel.hpp
    qt_player/include/dusktune/radio_page.hpp
    qt_player/include/dusktune/podcast_directory.hpp
    qt_player/include/dusktune/audiobooks_page.hpp
    qt_player/include/dusktune/audiobooks.hpp
    qt_player/include/dusktune/dialogs/audiobook_dialog.hpp
    qt_player/include/dusktune/link_download.hpp
    qt_player/include/dusktune/link_preview.hpp
    qt_player/include/dusktune/stream_sound.hpp
    qt_player/include/dusktune/dialogs/missing_covers_dialog.hpp
    qt_player/include/dusktune/widgets/edit_waveform.hpp
    qt_player/include/dusktune/dialogs/song_editor_dialog.hpp
    qt_player/include/dusktune/windows_integration.hpp
    qt_player/include/dusktune/device_sound_controller.hpp
    qt_player/include/dusktune/output_device_monitor.hpp
    common/include/dusktune/sync/sync_link.hpp
    common/include/dusktune/sync/sync_engine.hpp
    qt_player/include/dusktune/sync/sync_page.hpp
    qt_player/include/dusktune/sync/sync_player.hpp
    qt_player/include/dusktune/sync/sync_dialog.hpp
    qt_player/include/dusktune/sync/sync_plan_list.hpp
    qt_player/include/dusktune/sync/sync_pairing_dialog.hpp
    qt_player/include/dusktune/sync/sync_camera.hpp

    # App icon for setWindowIcon(); app_icon.rc below puts the .ico into the .exe itself.
    resources/icons.qrc
    # Translations and the About pages.
    resources/text.qrc
    # AutoEq's headphone corrections.
    resources/headphones.qrc
    ${MODEL_RESOURCES}
)

target_compile_definitions(dusktune PRIVATE DUSKTUNE_VERSION="${PROJECT_VERSION}")

target_include_directories(dusktune PRIVATE
    common/include
    qt_player/include
    vendor
)

target_link_libraries(dusktune PRIVATE Qt6::Widgets Qt6::Network Qt6::Multimedia Qt6::MultimediaWidgets Qt6::Svg PkgConfig::TAGLIB PkgConfig::FFMPEG onnxruntime::onnxruntime OpenSSL::Crypto ZXing::ZXing)

# Known artists' names, read from beside the .exe: 44 MB is too big for a resource. The app works without it.
add_custom_command(TARGET dusktune POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:dusktune>/data
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/resources/data/artists.names $<TARGET_FILE_DIR:dusktune>/data)

if(WIN32)
    # miniaudio's WASAPI output
    target_link_libraries(dusktune PRIVATE ole32 winmm)
    # DPAPI in secret_store.cpp
    target_link_libraries(dusktune PRIVATE crypt32)
    # Finding the network with a gateway, and closing one direction of a connection (sync_link.cpp)
    target_link_libraries(dusktune PRIVATE iphlpapi ws2_32)
    # Media controls and taskbar buttons (windows_integration.cpp)
    target_link_libraries(dusktune PRIVATE runtimeobject shcore shlwapi uuid)
    target_sources(dusktune PRIVATE resources/app_icon.rc)
    # Windows finds the older onnxruntime.dll in System32 before PATH, but one next to the .exe before both.
    add_custom_command(TARGET dusktune POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:onnxruntime::onnxruntime> $<TARGET_FILE_DIR:dusktune>)
elseif(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(dusktune PRIVATE Threads::Threads dl m)
elseif(APPLE)
    target_link_libraries(dusktune PRIVATE "-framework CoreAudio" "-framework CoreFoundation" "-framework AudioToolbox")
endif()