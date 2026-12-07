//---------------------------------------------
// @file: platform/macos/Sources/SmartNumericFields.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-07
// @description: AppKit-backed SwiftUI numeric helpers providing automatic CW cut-number conversion (N/n -> 9) and smart digit-by-digit RST auto-selection & auto-tabbing.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import SwiftUI

/// @brief Utility converting standard amateur radio CW cut-number shorthand (`N`/`n` -> `9`) in numeric fields.
enum CutNumberConverter {
    /// @brief Replaces `'N'` and `'n'` with `'9'` and optionally strips non-numeric characters.
    /// @param raw Input string typed or pasted by the operator.
    /// @param allowDecimal When `true`, preserves a single decimal point (e.g., for `FREQ (MHz)` or power).
    /// @param maxLength Optional maximum character count cap.
    /// @return Sanitized numeric string with `N`/`n` converted to `'9'`.
    static func sanitizeNumeric(_ raw: String, allowDecimal: Bool = false, maxLength: Int? = nil) -> String {
        var out = ""
        var sawDot = false
        for ch in raw {
            if ch == "N" || ch == "n" {
                out.append("9")
            } else if ch >= "0" && ch <= "9" {
                out.append(ch)
            } else if allowDecimal && ch == "." && !sawDot {
                sawDot = true
                out.append(".")
            }
            if let limit = maxLength, out.count >= limit {
                break
            }
        }
        return out
    }
}

/// @brief Custom `NSTextField` subclass intercepting mouse clicks and focus entry to immediately
///        highlight digit index `0` of a 3-digit CW RST signal report (`599`).
final class SmartRstNSTextField: NSTextField {
    /// @brief Callback fired on the main thread when the field becomes first responder.
    var onFocusEntered: (() -> Void)?

    /// @brief Selects digit `0` right after AppKit activates the field editor on Tab or programmatic focus.
    override func becomeFirstResponder() -> Bool {
        let ok = super.becomeFirstResponder()
        if ok {
            DispatchQueue.main.async { [weak self] in
                self?.selectDigit(at: 0)
                self?.onFocusEntered?()
            }
        }
        return ok
    }

    /// @brief Selects digit `0` when the operator clicks into the RST field with the mouse.
    override func mouseDown(with event: NSEvent) {
        super.mouseDown(with: event)
        DispatchQueue.main.async { [weak self] in
            self?.selectDigit(at: 0)
            self?.onFocusEntered?()
        }
    }

    /// @brief Highlights a single character slot (`0`, `1`, or `2`) inside the active `NSTextView` field editor.
    /// @param index Zero-based digit index (`0`, `1`, or `2`).
    func selectDigit(at index: Int) {
        if stringValue.count < 3 {
            stringValue = "599"
        }
        let clamped = min(max(index, 0), max(0, stringValue.count - 1))
        if let editor = currentEditor() {
            editor.selectedRange = NSRange(location: clamped, length: 1)
        }
    }
}

/// @brief SwiftUI wrapper around `SmartRstNSTextField` delivering contest-grade RST keyboard UX:
///        1. Tabbing or clicking into the field automatically highlights digit 0.
///        2. Typing `1`–`9` (or `N`/`n`, automatically converted to `9`) replaces that digit and
///           advances the selection highlight to digit 1, then digit 2.
///        3. Immediately after the 3rd digit is entered, invokes `onAdvanceNext` to auto-tab focus
///           (`RST Rcvd` -> `RST Sent` -> `Name / QTH / Notes`).
struct SmartRstField: NSViewRepresentable {
    /// @brief Two-way binding to the 3-digit RST report string (e.g., `"599"`).
    @Binding var text: String
    /// @brief Monotonic counter incremented by parent view to programmatically focus this RST field at digit 0.
    var focusTrigger: Int = 0
    /// @brief Callback fired immediately after the 3rd digit is typed (or on Enter/Tab) to move focus onward.
    var onAdvanceNext: () -> Void

    /// @brief Creates the AppKit delegate coordinator managing digit-by-digit replacement and cut-number conversion.
    func makeCoordinator() -> Coordinator {
        Coordinator(self)
    }

    /// @brief Instantiates and styles the dark monospace `SmartRstNSTextField`.
    func makeNSView(context: Context) -> SmartRstNSTextField {
        let tf = SmartRstNSTextField(string: normalizedRst(text))
        tf.isBordered = false
        tf.drawsBackground = false
        tf.focusRingType = .none
        tf.font = NSFont.monospacedSystemFont(ofSize: 13.5, weight: .bold)
        tf.textColor = .white
        tf.alignment = .left
        tf.delegate = context.coordinator
        tf.onFocusEntered = { [weak coordinator = context.coordinator] in
            coordinator?.activeDigitIndex = 0
        }
        context.coordinator.textField = tf
        return tf
    }

    /// @brief Synchronizes external model changes (such as QSO reset to `"599"`) and programmatic focus triggers.
    func updateNSView(_ nsView: SmartRstNSTextField, context: Context) {
        context.coordinator.parent = self
        let target = normalizedRst(text)
        if nsView.stringValue != target {
            nsView.stringValue = target
        }
        if context.coordinator.lastFocusTrigger != focusTrigger {
            context.coordinator.lastFocusTrigger = focusTrigger
            DispatchQueue.main.async {
                nsView.window?.makeFirstResponder(nsView)
                nsView.selectDigit(at: 0)
                context.coordinator.activeDigitIndex = 0
            }
        }
    }

    /// @brief Normalizes any RST draft to 3 digits with `N`/`n` -> `9` conversion (defaulting to `"599"`).
    private func normalizedRst(_ raw: String) -> String {
        let clean = CutNumberConverter.sanitizeNumeric(raw, allowDecimal: false, maxLength: 3)
        if clean.count == 3 {
            return clean
        }
        if clean.isEmpty {
            return "599"
        }
        return clean.padding(toLength: 3, withPad: "9", startingAt: 0)
    }

    /// @brief `NSTextFieldDelegate` coordinator driving per-digit replacement, `N`/`n` -> `9` mapping, and auto-tabbing.
    final class Coordinator: NSObject, NSTextFieldDelegate {
        var parent: SmartRstField
        weak var textField: SmartRstNSTextField?
        var activeDigitIndex: Int = 0
        var lastFocusTrigger: Int = 0
        private var isMutating: Bool = false

        init(_ parent: SmartRstField) {
            self.parent = parent
            self.lastFocusTrigger = parent.focusTrigger
        }

        /// @brief Intercepts Return/Tab commands cleanly to advance to the next QSO field.
        func control(_ control: NSControl, textView: NSTextView, doCommandBy commandSelector: Selector) -> Bool {
            if commandSelector == #selector(NSResponder.insertNewline(_:)) ||
               commandSelector == #selector(NSResponder.insertTab(_:)) {
                parent.onAdvanceNext()
                return true
            }
            return false
        }

        /// @brief Processes each typed character: maps `N`/`n` -> `9`, updates the active digit slot,
        ///        highlights the next digit (`0 -> 1 -> 2`), and auto-tabs after digit 2.
        func controlTextDidChange(_ obj: Notification) {
            guard !isMutating, let tf = textField else { return }
            isMutating = true
            defer { isMutating = false }

            let raw = tf.stringValue
            let prevDigits = Array(parent.normalizedRst(parent.text))
            let clean = CutNumberConverter.sanitizeNumeric(raw, allowDecimal: false)

            // Identify the newly typed digit (handling both single-selection replacement and full-string entry).
            var updated = prevDigits
            let idx = min(max(activeDigitIndex, 0), 2)

            if clean.count == 3 {
                updated = Array(clean)
            } else if clean.count == 1, let ch = clean.first {
                updated[idx] = ch
            } else if clean.count == 2 {
                // User replaced a selected digit or backspaced; locate changed digit cleanly.
                let arr = Array(clean)
                if idx < arr.count {
                    updated[idx] = arr[idx]
                }
            } else if clean.count > 3 {
                // Inserted a character while cursor wasn't replacing; pull the character right at `idx`.
                let arr = Array(clean)
                let insertedChar = arr[min(idx, arr.count - 1)]
                updated[idx] = insertedChar
            } else {
                // Non-numeric / invalid keystroke: restore previous digits and keep selection on current slot.
                tf.stringValue = String(prevDigits)
                tf.selectDigit(at: idx)
                return
            }

            // Enforce CW RST digit range ('1'..'9') on typed slot.
            if updated[idx] == "0" {
                updated[idx] = prevDigits[idx]
                tf.stringValue = String(updated)
                tf.selectDigit(at: idx)
                return
            }

            let finalStr = String(updated)
            tf.stringValue = finalStr
            parent.text = finalStr

            // Advance highlight 0 -> 1 -> 2, and auto-tab immediately after the 3rd digit is entered!
            if idx < 2 {
                activeDigitIndex = idx + 1
                DispatchQueue.main.async {
                    tf.selectDigit(at: idx + 1)
                }
            } else {
                activeDigitIndex = 0
                DispatchQueue.main.async { [parent] in
                    parent.onAdvanceNext()
                }
            }
        }
    }
}
