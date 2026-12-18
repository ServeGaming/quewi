# Helper: declare a Qt Test executable, register it with CTest, and
# accumulate its name so the Windows PATH fix-up below covers it
# automatically. Previously the foreach list of names was maintained
# by hand and a new test silently couldn't find Qt's DLLs on Windows
# if you forgot to append to it.
set(_quewi_test_names "")
function(quewi_add_test name)
    set(_src "test_${name}.cpp")
    qt_add_executable(test_${name} ${_src})
    target_link_libraries(test_${name} PRIVATE ${ARGN})
    add_test(NAME ${name} COMMAND test_${name})
    list(APPEND _quewi_test_names ${name})
    set(_quewi_test_names "${_quewi_test_names}" PARENT_SCOPE)
endfunction()

quewi_add_test(smoke        Qt6::Test quewi_core)
quewi_add_test(fade         Qt6::Test quewi_audio)
quewi_add_test(osc_codec    Qt6::Test Qt6::Gui quewi_osc)
quewi_add_test(osc_pattern  Qt6::Test quewi_osc)
quewi_add_test(osc_slip     Qt6::Test quewi_osc)
quewi_add_test(osc_loopback Qt6::Test Qt6::Network quewi_osc)
# Reading an Eos desk's state back over TCP 3032 (a fake desk on localhost).
quewi_add_test(eos_feedback Qt6::Test Qt6::Network quewi_osc)
quewi_add_test(audio_smoke  Qt6::Test Qt6::Multimedia quewi_audio)
# The real-time mixer rendered offline (audio::OfflineRenderer): fades,
# loops, stops and pause checked sample by sample.
quewi_add_test(mixer        Qt6::Test Qt6::Multimedia quewi_audio)
# Vamps, repeats, holds and skips (Stage|Tracks-style) through the mixer.
quewi_add_test(play_events  Qt6::Test Qt6::Multimedia quewi_audio)
# Video cue soundtracks and video <-> audio cue conversion.
quewi_add_test(video_sound  Qt6::Test Qt6::Multimedia quewi_video quewi_audio)
# The effects rack: every effect type, the presets, and effect-edit saving.
quewi_add_test(effects      Qt6::Test Qt6::Multimedia quewi_audio)
# Lighting triggers: model, saving, and when a playing song sends each one.
quewi_add_test(light_triggers Qt6::Test Qt6::Multimedia quewi_audio)
# Manual RAM benchmark for long files; skips unless QUEWI_MEM_PROBE_FILE is set.
quewi_add_test(long_file_memory Qt6::Test Qt6::Multimedia quewi_audio)
if(WIN32)
    target_link_libraries(test_long_file_memory PRIVATE psapi)
endif()
quewi_add_test(vbap         Qt6::Test quewi_audio)
quewi_add_test(trajectory   Qt6::Test quewi_audio)
# Parked object audio (core/Features.h): its saved settings survive a round trip.
quewi_add_test(object_audio_parked Qt6::Test quewi_audio)
quewi_add_test(artnet       Qt6::Test Qt6::Network quewi_lighting)
quewi_add_test(x32_value    Qt6::Test quewi_mix)
quewi_add_test(console_link Qt6::Test quewi_mix)
quewi_add_test(x32_link     Qt6::Test Qt6::Network quewi_mix)
quewi_add_test(mix_show     Qt6::Test quewi_mix)
quewi_add_test(tmix_import  Qt6::Test Qt6::Sql quewi_mix)
# QLab workspace import: the binary plist / NSKeyedArchiver readers and the cue mapping.
quewi_add_test(qlab_import  Qt6::Test Qt6::Sql quewi_show)
target_compile_definitions(test_qlab_import PRIVATE QLAB_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/qlab")
# Collaboration: workspace <-> JSON, and the mirror's ops applied to a second workspace.
quewi_add_test(collab_mirror Qt6::Test Qt6::Network quewi_collab)
# Collaboration over TCP/UDP on 127.0.0.1: host + guests, edits, files, safety.
quewi_add_test(collab_net Qt6::Test Qt6::Network quewi_collab)
# The edit history: collaboration ops in, one sentence per change out; the cap,
# last editor per cue.
quewi_add_test(edit_history Qt6::Test quewi_core)
# GoEngine's shared-outputs hooks: the router, remote-action mode, transport
# forwarding. Same GoEngine trick.
quewi_add_test(go_remote Qt6::Test Qt6::Widgets Qt6::Multimedia quewi_ui)
target_sources(test_go_remote PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)
target_include_directories(test_go_remote PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
quewi_add_test(mix_persistence Qt6::Test Qt6::Sql quewi_mix quewi_show)
# Crash-journal locks: a running instance's journal is never recovered or
# deleted by another; a crashed one's is.
quewi_add_test(journal_lock Qt6::Test quewi_show)
quewi_add_test(dm7_value    Qt6::Test quewi_mix)
quewi_add_test(dm7_link     Qt6::Test Qt6::Network quewi_mix)
# Integration test against a real X32 emulator on 127.0.0.1:10023. Skips
# cleanly when nothing is listening (i.e. always, in CI), so it's safe to keep
# in the default set. See docs/dev/session-handoff.md for the emulator.
quewi_add_test(x32_emulator Qt6::Test Qt6::Network quewi_mix)
# MixGridModel is a plain QAbstractTableModel over the mix show, so it's
# compiled in directly rather than linked against quewi_ui. quewi_ui pulls in
# GoEngine, which lives in the app target — the app links both so it resolves
# there, but a test that only wants the grid model shouldn't have to drag a
# cue engine along behind it.
quewi_add_test(mix_grid     Qt6::Test Qt6::Widgets quewi_mix)
target_sources(test_mix_grid PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/MixGridModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/Theme.cpp
)

# The soundboard view. CartView reads the GoEngine (for the playing glow),
# and GoEngine lives in the app target, so compile it in — same trick as the
# mix grid above.
quewi_add_test(cart_view    Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_cart_view PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The audio editor's track/effect lifetimes (audit A7). Same GoEngine trick.
quewi_add_test(audio_editor Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_audio_editor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The lighting-trigger UI: the editor's Lighting tab, the timeline's marker
# lane, and the Inspector's way in. Same GoEngine trick.
# Ctrl+wheel zoom on the cue list.
quewi_add_test(transport_bar Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_transport_bar PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

quewi_add_test(cue_list_zoom Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_cue_list_zoom PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# Trackpad vs mouse wheel: timeline zoom / pan and the app's smooth scroll.
quewi_add_test(wheel_input Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_wheel_input PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The safe key: hold it to GO / delete (Preferences → Show Mode).
quewi_add_test(safe_key Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_safe_key PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

quewi_add_test(light_triggers_ui Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_light_triggers_ui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The vamps UI: the timeline's VAMPS lane and the editor's Vamps tab. Same
# GoEngine trick.
quewi_add_test(play_events_ui Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_play_events_ui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The video editor: In/Out + picture fades on the cue, the timeline's
# handles, the editor window, and a playing picture honouring them (the last
# few need QUEWI_TEST_VIDEO_FILE; they skip in CI). Same GoEngine trick.
quewi_add_test(video_editor Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_video_editor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The Lighting Desk setup dialog (Tools → Lighting Desk…). Same GoEngine trick.
quewi_add_test(lighting_desk_dialog Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_lighting_desk_dialog PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The stage-manager screen (Show Mode) and the dockable Lighting panel, fed
# ShowSnapshots directly. Same GoEngine trick.
quewi_add_test(show_mode_view Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_show_mode_view PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# Reading cue lists off an Eos desk (osc::EosCueLists) against a fake desk.
quewi_add_test(eos_cue_lists Qt6::Test Qt6::Network quewi_osc)
# Finding a show's tracks again after it moves to another computer.
quewi_add_test(media_relink Qt6::Test quewi_core quewi_audio)
# The Matrix List's intermeshing rules — pure logic, no UI.
quewi_add_test(matrix_model Qt6::Test quewi_core)
# A Matrix List through a real show file; old show files still open.
quewi_add_test(matrix_persistence Qt6::Test Qt6::Sql quewi_core quewi_show)
# The Matrix List view, what feeds it, and Show Mode's merged COMING UP.
# Same GoEngine trick.
quewi_add_test(matrix_view Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_matrix_view PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
    # The app's theme (QSS + fonts), for QUEWI_RENDER_DIR renders.
    ${CMAKE_SOURCE_DIR}/resources/resources.qrc
)

# Recording lighting triggers from the desk: the take, the Eos link's "cue
# fired", timing against a playhead with a fake desk, keeping a take. Same
# GoEngine trick.
quewi_add_test(desk_recording Qt6::Test Qt6::Widgets Qt6::Network quewi_ui)
target_sources(test_desk_recording PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The command menu (Ctrl+K / the leader key): fuzzy ranking, what's in it,
# mnemonics and drill-down, the leader key, Show Mode filtering. Same
# GoEngine trick.
quewi_add_test(command_menu Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_command_menu PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# The collaboration UI: the Host / Join dialog and the Collaboration panel,
# fed plain data (no network). Same GoEngine trick.
quewi_add_test(collab_ui Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_collab_ui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
    # The app's theme (QSS + fonts), for QUEWI_RENDER_DIR renders.
    ${CMAKE_SOURCE_DIR}/resources/resources.qrc
)

# Show Recorder (docs/dev/show-recorder.md): the BWF/RF64 writer + reader,
# timecode math with LTC/MTC decoding, and the engine end to end with a fake
# capture source (no audio hardware).
quewi_add_test(record_formats  Qt6::Test quewi_record)
quewi_add_test(record_timecode Qt6::Test quewi_record)
quewi_add_test(show_recorder   Qt6::Test quewi_record)
# Phase 2: open a take, its stems' mix, peaks, undo, playback (no device),
# the audio editor on a stem, exports; alsoPerChannelFiles at record time.
quewi_add_test(recording_session Qt6::Test quewi_record)

# The Record Show window (ui::RecorderWindow) over the show recorder: what it
# puts in the settings, prefills, and shows when it can't record. Same
# GoEngine trick.
quewi_add_test(recorder_window Qt6::Test Qt6::Widgets quewi_ui quewi_record)
target_sources(test_recorder_window PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
    # The app's theme (QSS + fonts), for QUEWI_RENDER_DIR renders.
    ${CMAKE_SOURCE_DIR}/resources/resources.qrc
)

# The Recording window (ui::RecordingWindow, Show Recorder phase 2): a lane per
# stem, markers, selection, export, the hand-off to the audio editor. Same
# GoEngine trick.
#
# Until the real engine (src/record/RecordingSession.cpp) is in quewi_record,
# this test brings its own made-up one: src/record/RecordingSessionStub.cpp,
# compiled here and nowhere else. Once the real one exists the stub is left
# out, and the test needs a real take to open (see openTake() in the test).
quewi_add_test(recording_window Qt6::Test Qt6::Widgets quewi_ui quewi_record)
target_sources(test_recording_window PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
    # The app's theme (QSS + fonts), for QUEWI_RENDER_DIR renders.
    ${CMAKE_SOURCE_DIR}/resources/resources.qrc
)
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/src/record/RecordingSession.cpp")
    target_sources(test_recording_window PRIVATE
        ${CMAKE_SOURCE_DIR}/src/record/RecordingSessionStub.cpp
        # Not in quewi_ui yet (src/ui/CMakeLists.txt adds them with the engine).
        ${CMAKE_SOURCE_DIR}/src/ui/RecordingWidgets.h
        ${CMAKE_SOURCE_DIR}/src/ui/RecordingWidgets.cpp
        ${CMAKE_SOURCE_DIR}/src/ui/RecordingWindow.h
        ${CMAKE_SOURCE_DIR}/src/ui/RecordingWindow.cpp
    )
    target_compile_definitions(test_recording_window PRIVATE QUEWI_RECORDING_STUB=1)
endif()

# On Windows, Qt's DLLs need to be reachable via PATH at test runtime.
if(WIN32)
    foreach(name ${_quewi_test_names})
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
        )
    endforeach()
endif()

# Trial licensing: Ed25519-signed licenses checked offline, the clock check,
# the activation screen against a fake license server.
quewi_add_test(license Qt6::Test Qt6::Widgets Qt6::Network monocypher)
target_sources(test_license PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/License.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/ActivationDialog.cpp
    ${CMAKE_SOURCE_DIR}/resources/resources.qrc)
target_compile_definitions(test_license PRIVATE QUEWI_LICENSING=1 QUEWI_LICENSE_PUBKEY="00")
target_include_directories(test_license PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/app)

# A long cue name mustn't widen the Inspector (the cue pickers).
quewi_add_test(inspector_layout Qt6::Test Qt6::Widgets quewi_ui)
target_sources(test_inspector_layout PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)

# GO on a track that hasn't finished loading waits and plays it (it used to
# say "audio still decoding" and skip the cue).
quewi_add_test(go_loading Qt6::Test Qt6::Widgets Qt6::Multimedia quewi_ui)
target_sources(test_go_loading PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/app/GoEngine.cpp
)
target_include_directories(test_go_loading PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
