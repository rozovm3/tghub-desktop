# This file is part of TGHub, an unofficial client
# based on the official Telegram Desktop source.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

# TGHub Sync without the application. With "server <link> <folder>" it tries
# two devices against a server on this computer.
add_executable(test_tghub_sync)
init_non_host_target(test_tghub_sync "(tests)")

target_precompile_headers(test_tghub_sync PRIVATE ${src_loc}/mtproto/mtproto_pch.h)
nice_target_sources(test_tghub_sync ${src_loc}
PRIVATE
    mtproto/details/mtproto_dump_to_text.cpp
    mtproto/details/mtproto_dump_to_text.h
    mtproto/mtproto_pch.h
    tests/test_named_checks.hpp
    tests/test_tghub_checks.hpp
    tests/test_tghub_sync.cpp
    tests/test_tghub_sync.h
    tests/test_tghub_sync_server.cpp
    tghub/tghub_sync.h
    tghub/tghub_sync_cbor.h
    tghub/tghub_sync_host.cpp
    tghub/tghub_sync_host.h
    tghub/tghub_sync_link.cpp
    tghub/tghub_sync_link.h
    tghub/tghub_sync_network.cpp
    tghub/tghub_sync_network.h
    tghub/tghub_sync_rows.cpp
    tghub/tghub_sync_rows.h
    tghub/tghub_sync_types.h
)

target_include_directories(test_tghub_sync PRIVATE ${src_loc})

target_link_libraries(test_tghub_sync
PRIVATE
    tdesktop::td_scheme
    desktop-app::lib_tl
    desktop-app::lib_base
    desktop-app::lib_storage
    desktop-app::external_openssl
    desktop-app::external_qt
    desktop-app::external_qt_static_plugins
    desktop-app::external_tdesktop_rust
    desktop-app::external_zlib
)

# What saved messages look like on the disk and to the other devices.
add_executable(test_tghub_history)
init_non_host_target(test_tghub_history "(tests)")

target_precompile_headers(test_tghub_history PRIVATE ${src_loc}/mtproto/mtproto_pch.h)
nice_target_sources(test_tghub_history ${src_loc}
PRIVATE
    data/data_msg_id.h
    data/data_peer_id.cpp
    data/data_peer_id.h
    mtproto/details/mtproto_dump_to_text.cpp
    mtproto/details/mtproto_dump_to_text.h
    mtproto/mtproto_pch.h
    tests/test_named_checks.hpp
    tests/test_tghub_checks.hpp
    tests/test_tghub_history.cpp
    tghub/tghub_message_kinds.h
    tghub/tghub_message_record.cpp
    tghub/tghub_message_record.h
    tghub/tghub_sync_ghost.cpp
    tghub/tghub_sync_ghost.h
    tghub/tghub_sync_translate.cpp
    tghub/tghub_sync_translate.h
)

target_include_directories(test_tghub_history PRIVATE ${src_loc})

target_link_libraries(test_tghub_history
PRIVATE
    tdesktop::td_scheme
    desktop-app::lib_tl
    desktop-app::lib_ui
    desktop-app::lib_base
    desktop-app::lib_storage
    desktop-app::external_qt
    desktop-app::external_qt_static_plugins
    desktop-app::external_zlib
)

foreach(name test_tghub_sync test_tghub_history)
    set_target_properties(${name} PROPERTIES
        EXCLUDE_FROM_ALL TRUE
        EXCLUDE_FROM_DEFAULT_BUILD TRUE
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${name}
    )
endforeach()
