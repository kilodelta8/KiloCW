//---------------------------------------------
// @file: platform/macos/BridgingHeader.h
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Objective-C/C bridging header exposing the libkilocw_core C ABI to the native macOS Swift target.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#ifndef KILOCW_MACOS_BRIDGING_HEADER_H
#define KILOCW_MACOS_BRIDGING_HEADER_H

/// @brief Imports the cross-platform C ABI bridge (`libkilocw_core`) so Swift
///        sources can call DSP, waterfall, TX keyer, serial, and ADIF 3.1.4 APIs directly.
#include "kilocw/kilocw_bridge.h"

/// @brief Imports the Objective-C `@try/@catch` bridge so Swift can safely trap
///        CoreAudio/AVFAudio `NSException`s without crashing (`SIGABRT`).
#import "Sources/ObjCExceptionCatcher.h"

#endif
