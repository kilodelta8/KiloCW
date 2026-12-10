//---------------------------------------------
// @file: platform/macos/BridgingHeader.h
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Objective-C/C bridging header exposing libkilocw_core and the ObjC exception catcher to Swift.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#ifndef KILOCW_MACOS_BRIDGING_HEADER_H
#define KILOCW_MACOS_BRIDGING_HEADER_H

/// @brief Exposes the libkilocw_core C ABI (DSP, waterfall, keyer, serial, ADIF) to Swift.
#include "kilocw/kilocw_bridge.h"

/// @brief Exposes the Objective-C `@try/@catch` helper so Swift can trap CoreAudio/AVFAudio
///        `NSException`s instead of aborting with `SIGABRT`.
#import "Sources/ObjCExceptionCatcher.h"

#endif
