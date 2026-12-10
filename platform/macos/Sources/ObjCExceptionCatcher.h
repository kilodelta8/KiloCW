//---------------------------------------------
// @file: platform/macos/Sources/ObjCExceptionCatcher.h
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Objective-C @try/@catch wrapper preventing AVAudioEngine NSExceptions from aborting Swift.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#ifndef KILOCW_OBJC_EXCEPTION_CATCHER_H
#define KILOCW_OBJC_EXCEPTION_CATCHER_H

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// @brief Runs a non-escaping block inside `@try/@catch` so AVFAudio/CoreAudio
///        `NSException`s (e.g. `AVAudioIONodeImpl::SetOutputFormat`) become `NSError`
///        values instead of terminating with `SIGABRT`.
/// @param block Block to run.
/// @param outError Receives exception details if an `NSException` is caught.
/// @return `YES` on normal completion, `NO` if an exception was caught.
BOOL KiloCWTryCatchObjC(void (NS_NOESCAPE ^block)(void), NSError * _Nullable * _Nullable outError);

NS_ASSUME_NONNULL_END

#endif  // KILOCW_OBJC_EXCEPTION_CATCHER_H
