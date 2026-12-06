//---------------------------------------------
// @file: platform/macos/Sources/ObjCExceptionCatcher.m
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Implementation of Objective-C NSException guard for macOS CoreAudio/AVAudioEngine calls
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

#import "ObjCExceptionCatcher.h"

/// @brief Executes @p block inside `@try/@catch (NSException *)`, converting any thrown
///        Objective-C exception (name, reason, call stack) into a structured `NSError`.
BOOL KiloCWTryCatchObjC(void (NS_NOESCAPE ^block)(void), NSError * _Nullable * _Nullable outError) {
    @try {
        if (block != nil) {
            block();
        }
        return YES;
    } @catch (NSException *exception) {
        if (outError != NULL) {
            NSString *name = exception.name ?: @"NSException";
            NSString *reason = exception.reason ?: @"Unknown Objective-C exception";
            NSArray<NSString *> *stack = exception.callStackSymbols ?: @[];
            NSString *summary = [NSString stringWithFormat:@"%@: %@", name, reason];
            NSMutableDictionary *info = [NSMutableDictionary dictionary];
            info[NSLocalizedDescriptionKey] = summary;
            info[@"NSExceptionName"] = name;
            info[@"NSExceptionReason"] = reason;
            if (stack.count > 0) {
                NSUInteger limit = MIN(stack.count, (NSUInteger)12);
                NSArray<NSString *> *topFrames = [stack subarrayWithRange:NSMakeRange(0, limit)];
                info[@"NSExceptionCallStack"] = [topFrames componentsJoinedByString:@"\n"];
            }
            *outError = [NSError errorWithDomain:@"org.kilocw.ObjCException"
                                            code:-1001
                                        userInfo:info];
        }
        return NO;
    }
}
