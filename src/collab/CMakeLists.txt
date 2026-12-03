# Collaboration: host + join over the local network (docs/dev/collaboration.md).
add_library(quewi_collab STATIC
    CollabTypes.h
    CollabTypes.cpp
    Identity.h
    Identity.cpp
    Roles.h
    Roles.cpp
    WorkspaceJson.h
    WorkspaceJson.cpp
    WorkspaceMirror.h
    WorkspaceMirror.cpp
    CollabProtocol.h
    CollabProtocol.cpp
    CollabHost.h
    CollabHost.cpp
    CollabGuest.h
    CollabGuest.cpp
)
target_include_directories(quewi_collab PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(quewi_collab PUBLIC Qt6::Core Qt6::Network quewi_core quewi_show quewi_audio quewi_mix)
