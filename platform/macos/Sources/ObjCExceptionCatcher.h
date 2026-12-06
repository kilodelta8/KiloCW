//---------------------------------------------
// @file: platform/macos/Sources/ObjCExceptionCatcher.h
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Objective-C @try/@catch bridge preventing AVAudioEngine NSExceptions from aborting Swift
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#ifndef KILOCW_OBJC_EXCEPTION_CATCHER_H
#define KILOCW_OBJC_EXCEPTION_CATCHER_H

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// @brief Executes a non-escaping block inside an Objective-C `@try/@catch` frame so
///        AVFAudio/CoreAudio `NSException`s (e.g. `AVAudioIONodeImpl::SetOutputFormat`)
///        are converted cleanly into `NSError` instead of terminating with `SIGABRT`.
/// @param block Work block to execute safely.
/// @param outError Optional out-parameter receiving the captured exception details on failure.
/// @return `YES` if `block` completed without throwing an `NSException`; `NO` if caught.
BOOL KiloCWTryCatchObjC(void (NS_NOESCAPE ^block)(void), NSError * _Nullable * _Nullable outError);

NS_ASSUME_NONNULL_END

#endif  // KILOCW_OBJC_EXCEPTION_CATCHER_H
