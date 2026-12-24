# This file is part of TGHub, an unofficial client
# based on the official Telegram Desktop source.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

# Files of saved messages that are locked, damaged or of a newer version.
add_executable(test_tghub_archive)
init_non_host_target(test_tghub_archive "(tests)")

target_precompile_headers(test_tghub_archive PRIVATE ${src_loc}/stdafx.h)
nice_target_sources(test_tghub_archive ${src_loc}
PRIVATE
    core/utils.cpp
    core/utils.h
    mtproto/details/mtproto_dump_to_text.cpp
    mtproto/details/mtproto_dump_to_text.h
    mtproto/mtproto_auth_key.cpp
    mtproto/mtproto_auth_key.h
    storage/details/storage_file_utilities.cpp
    storage/details/storage_file_utilities.h
    tests/test_named_checks.hpp
    tests/test_tghub_archive.cpp
    tghub/tghub_archive_files.cpp
    tghub/tghub_archive_files.h
)

target_include_directories(test_tghub_archive PRIVATE ${src_loc})

target_compile_definitions(test_tghub_archive
PRIVATE
    TDESKTOP_API_ID=0
    TDESKTOP_API_HASH=0
)

target_link_libraries(test_tghub_archive
PRIVATE
    tdesktop::td_scheme
    desktop-app::lib_tl
    desktop-app::lib_ui
    desktop-app::lib_base
    desktop-app::lib_storage
    desktop-app::lib_webview
    desktop-app::external_openssl
    desktop-app::external_qt
    desktop-app::external_qt_static_plugins
    desktop-app::external_zlib
)

set_target_properties(test_tghub_archive PROPERTIES
    EXCLUDE_FROM_ALL TRUE
    EXCLUDE_FROM_DEFAULT_BUILD TRUE
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test_tghub_archive
)
