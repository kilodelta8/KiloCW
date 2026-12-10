#---------------------------------------------
# @file: platform/macos/CMakeLists.txt
# @author: John Durham (KD8UFZ)
# @date: 2026-12-06
# @description: Stages KiloCW.app macOS bundle resources (AppIcon.icns, Info.plist, Waterfall.metal).
# @license: SPDX-License-Identifier: GPL-3.0-or-later
#---------------------------------------------
# Copyright (c) 2026 John Durham (KD8UFZ)

set(KILOCW_MACOS_ICON_SRC "${CMAKE_SOURCE_DIR}/assets/KiloCW.icns")
set(KILOCW_MACOS_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist")
set(KILOCW_MACOS_METAL_SHADER "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/Waterfall.metal")

# Overrideable by scripts/install-macos.sh to stage into a custom .app path.
set(KILOCW_MACOS_APP_BUNDLE "${CMAKE_BINARY_DIR}/KiloCW.app" CACHE PATH "Path to staged KiloCW.app bundle")

# @target kilocw_macos_resources
#   Copies Info.plist, Waterfall.metal, and KiloCW.icns into the .app bundle
#   and sets CFBundleIconFile to AppIcon in the staged Info.plist.
add_custom_target(kilocw_macos_resources
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${KILOCW_MACOS_APP_BUNDLE}/Contents/MacOS"
        "${KILOCW_MACOS_APP_BUNDLE}/Contents/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${KILOCW_MACOS_INFO_PLIST}"
        "${KILOCW_MACOS_APP_BUNDLE}/Contents/Info.plist"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${KILOCW_MACOS_METAL_SHADER}"
        "${KILOCW_MACOS_APP_BUNDLE}/Contents/Resources/Waterfall.metal"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${KILOCW_MACOS_ICON_SRC}"
        "${KILOCW_MACOS_APP_BUNDLE}/Contents/Resources/AppIcon.icns"
    COMMAND /usr/libexec/PlistBuddy -c "Set :CFBundleIconFile AppIcon"
        "${KILOCW_MACOS_APP_BUNDLE}/Contents/Info.plist"
    COMMENT "Staging macOS KiloCW.app resources (AppIcon.icns, Info.plist, Waterfall.metal)"
    VERBATIM
)
