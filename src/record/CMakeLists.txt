# The Show Recorder engine (docs/dev/show-recorder.md). No Widgets: the
# window lives in src/ui and drives ShowRecorder through its header.
add_library(quewi_record STATIC
    Timecode.h
    Timecode.cpp
    Ltc.h
    Ltc.cpp
    Mtc.h
    Mtc.cpp
    BwfFile.h
    BwfFile.cpp
    FmtRepair.h
    FmtRepair.cpp
    RecordingMeta.h
    RecordingMeta.cpp
    SpscRing.h
    CaptureSource.h
    CaptureSource.cpp
    ShowRecorder.h
    ShowRecorder.cpp
    RecordingSession.h
    RecordingSession.cpp
)
target_include_directories(quewi_record PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(quewi_record PUBLIC
    Qt6::Core
    Qt6::Gui        # QColor / QUndoStack (RecordingSession)
    Qt6::Multimedia
    quewi_audio     # RecordingSession: the audio editor's model + renderer
    rtmidi          # MTC: our own RtMidiIn with timing + sysex let through
)
target_include_directories(quewi_record PRIVATE ${rtmidi_SOURCE_DIR})
