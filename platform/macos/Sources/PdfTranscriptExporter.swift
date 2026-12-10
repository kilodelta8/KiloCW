//---------------------------------------------
// @file: platform/macos/Sources/PdfTranscriptExporter.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Multi-page CoreGraphics/AppKit PDF exporter for ephemeral RX/TX CW chat transcripts.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import CoreGraphics
import Foundation
import UniformTypeIdentifiers

/// @brief Immutable UI/export snapshot of a single chronological RX or TX message in the session chat stream.
struct ChatMessageModel: Identifiable, Equatable {
    /// @brief Monotonically increasing message identifier assigned by `libkilocw_core`.
    let id: UInt64
    /// @brief `true` for outgoing transmitted CW turns; `false` for decoded incoming RX turns.
    let isTx: Bool
    /// @brief Formatted UTC timestamp string (e.g., `17:24Z`).
    let utcTime: String
    /// @brief Operating frequency in MHz at the time the turn was recorded.
    let freqMhz: String
    /// @brief Derived amateur radio band label (e.g., `40m`).
    let band: String
    /// @brief Decoded or transmitted uppercase CW text body.
    let text: String
}

/// @brief CoreGraphics/AppKit PDF exporter for the current session's RX/TX transcript.
///        Renders color-coded chat turns, UTC timestamps, frequency/band metadata, and logged QSOs onto US Letter pages.
enum PdfTranscriptExporter {
    /// @brief Opens an `NSSavePanel` and writes the session transcript PDF to the selected URL.
    /// @param messages Chronological RX/TX messages from the current RAM-only session.
    /// @param recentQsos Logged QSOs summarized on page 1.
    /// @param utcDate Current UTC date (`YYYYMMDD`) for header and default filename.
    /// @param stationCallsign Operator station callsign (may be empty).
    /// @param gridSquare Operator grid square (may be empty).
    /// @param freqMhz Active operating frequency in MHz.
    /// @param band Active amateur band label.
    /// @param lockHz Active CW lock pitch in Hz.
    /// @return Status string on success/failure, or `nil` if cancelled.
    @MainActor
    static func export(
        messages: [ChatMessageModel],
        recentQsos: [QsoRecordModel],
        utcDate: String,
        stationCallsign: String,
        gridSquare: String,
        operatorSummary: String = "",
        freqMhz: String,
        band: String,
        lockHz: Float
    ) -> String? {
        let panel = NSSavePanel()
        panel.title = "Export CW Session Transcript (PDF)"
        let safeDate = utcDate.isEmpty ? "session" : utcDate
        panel.nameFieldStringValue = "kilocw_transcript_\(safeDate).pdf"
        panel.canCreateDirectories = true
        panel.allowedContentTypes = [.pdf]

        guard panel.runModal() == .OK, let url = panel.url else {
            return nil
        }

        let ok = renderPDF(
            to: url,
            messages: messages,
            recentQsos: recentQsos,
            utcDate: utcDate,
            stationCallsign: stationCallsign,
            gridSquare: gridSquare,
            operatorSummary: operatorSummary,
            freqMhz: freqMhz,
            band: band,
            lockHz: lockHz
        )
        return ok ? "Exported PDF to \(url.lastPathComponent)" : "Failed exporting PDF"
    }

    /// @brief Paginates and draws the transcript onto US Letter (612 x 792 pt) pages via `CGContext`.
    /// @param url Destination file URL.
    /// @param messages Chronological RX/TX turns.
    /// @param recentQsos Logged QSOs summarized on page 1 (up to 12 callsigns).
    /// @param utcDate UTC date string for the header.
    /// @param stationCallsign Operator callsign.
    /// @param gridSquare Operator grid square.
    /// @param freqMhz Operating frequency in MHz.
    /// @param band Derived band name.
    /// @param lockHz Locked CW pitch in Hz.
    /// @return `true` if the PDF was written; `false` if context creation failed.
    private static func renderPDF(
        to url: URL,
        messages: [ChatMessageModel],
        recentQsos: [QsoRecordModel],
        utcDate: String,
        stationCallsign: String,
        gridSquare: String,
        operatorSummary: String,
        freqMhz: String,
        band: String,
        lockHz: Float
    ) -> Bool {
        var mediaBox = CGRect(x: 0, y: 0, width: 612, height: 792)
        guard let ctx = CGContext(url as CFURL, mediaBox: &mediaBox, nil) else {
            return false
        }

        let margin: CGFloat = 44
        let contentWidth = mediaBox.width - margin * 2
        let pageTopY = mediaBox.height - margin
        let pageBottomY = margin + 24

        let titleAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 15, weight: .bold),
            .foregroundColor: NSColor(calibratedRed: 0.08, green: 0.12, blue: 0.18, alpha: 1.0),
        ]
        let metaAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 9.5, weight: .regular),
            .foregroundColor: NSColor(calibratedWhite: 0.35, alpha: 1.0),
        ]
        let rxPrefixAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 10.5, weight: .bold),
            .foregroundColor: NSColor(calibratedRed: 0.04, green: 0.48, blue: 0.42, alpha: 1.0),
        ]
        let rxBodyAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 10.5, weight: .regular),
            .foregroundColor: NSColor(calibratedRed: 0.06, green: 0.24, blue: 0.22, alpha: 1.0),
        ]
        let txPrefixAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 10.5, weight: .bold),
            .foregroundColor: NSColor(calibratedRed: 0.76, green: 0.40, blue: 0.02, alpha: 1.0),
        ]
        let txBodyAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 10.5, weight: .semibold),
            .foregroundColor: NSColor(calibratedRed: 0.35, green: 0.18, blue: 0.02, alpha: 1.0),
        ]
        let qsoHeaderAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: 10, weight: .bold),
            .foregroundColor: NSColor(calibratedRed: 0.12, green: 0.25, blue: 0.45, alpha: 1.0),
        ]

        var pageNum = 0
        var cursorY: CGFloat = pageTopY

        /// @brief Opens a new PDF page with a flipped AppKit context and draws the header and divider.
        func beginPage() {
            pageNum += 1
            ctx.beginPDFPage(nil)
            // Flip CGContext to top-left origin so NSAttributedString lays out top-down.
            ctx.saveGState()
            ctx.translateBy(x: 0, y: mediaBox.height)
            ctx.scaleBy(x: 1, y: -1)
            NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)
            cursorY = margin

            if pageNum == 1 {
                let title = NSAttributedString(string: "KiloCW — CW QSO Session Transcript", attributes: titleAttrs)
                title.draw(at: CGPoint(x: margin, y: cursorY))
                cursorY += 22

                let stationPart = stationCallsign.isEmpty ? "Station: —" : "Station: \(stationCallsign)"
                let gridPart = gridSquare.isEmpty ? "" : " (\(gridSquare))"
                let opPart = operatorSummary.isEmpty ? "" : "  |  \(operatorSummary)"
                let bandPart = band.isEmpty ? "" : " (\(band))"
                let metaLine = "\(stationPart)\(gridPart)\(opPart)  |  UTC Date: \(utcDate)  |  Freq: \(freqMhz) MHz\(bandPart)  |  Pitch: \(Int(lockHz.rounded())) Hz"
                let meta = NSAttributedString(string: metaLine, attributes: metaAttrs)
                meta.draw(at: CGPoint(x: margin, y: cursorY))
                cursorY += 16

                if !recentQsos.isEmpty {
                    let calls = recentQsos.prefix(12).map { "\($0.callsign) (\($0.band.isEmpty ? $0.freqMhz : $0.band))" }.joined(separator: ", ")
                    let qsoStr = NSAttributedString(string: "Logged QSOs: \(calls)", attributes: qsoHeaderAttrs)
                    let rect = qsoStr.boundingRect(with: CGSize(width: contentWidth, height: 60), options: [.usesLineFragmentOrigin])
                    qsoStr.draw(in: CGRect(x: margin, y: cursorY, width: contentWidth, height: ceil(rect.height) + 2))
                    cursorY += ceil(rect.height) + 8
                }
            } else {
                let cont = NSAttributedString(string: "KiloCW Session Transcript (Page \(pageNum))", attributes: metaAttrs)
                cont.draw(at: CGPoint(x: margin, y: cursorY))
                cursorY += 16
            }

            ctx.setStrokeColor(CGColor(red: 0.78, green: 0.82, blue: 0.86, alpha: 1.0))
            ctx.setLineWidth(0.75)
            ctx.move(to: CGPoint(x: margin, y: cursorY))
            ctx.addLine(to: CGPoint(x: margin + contentWidth, y: cursorY))
            ctx.strokePath()
            cursorY += 12
        }

        /// @brief Draws the page footer, clears the flipped AppKit context, and closes the PDF page.
        func endPage() {
            let footer = NSAttributedString(
                string: "Generated by KiloCW v0.0.4-alpha (GPL-3.0-or-later)  •  Page \(pageNum)",
                attributes: metaAttrs
            )
            footer.draw(at: CGPoint(x: margin, y: mediaBox.height - margin + 4))
            NSGraphicsContext.current = nil
            ctx.restoreGState()
            ctx.endPDFPage()
        }

        beginPage()

        if messages.isEmpty {
            let empty = NSAttributedString(string: "(No RX/TX chat messages recorded in current session.)", attributes: metaAttrs)
            empty.draw(at: CGPoint(x: margin, y: cursorY))
        } else {
            let maxY = mediaBox.height - pageBottomY
            for msg in messages {
                let trimmed = msg.text.trimmingCharacters(in: .whitespacesAndNewlines)
                if trimmed.isEmpty { continue }

                let line = NSMutableAttributedString()
                let tag = "[\(msg.utcTime) \(msg.isTx ? "TX" : "RX")] "
                line.append(NSAttributedString(string: tag, attributes: msg.isTx ? txPrefixAttrs : rxPrefixAttrs))
                line.append(NSAttributedString(string: trimmed, attributes: msg.isTx ? txBodyAttrs : rxBodyAttrs))

                let bounds = line.boundingRect(
                    with: CGSize(width: contentWidth - 16, height: 10000),
                    options: [.usesLineFragmentOrigin, .usesFontLeading]
                )
                let boxH = ceil(bounds.height) + 10

                if cursorY + boxH > maxY {
                    endPage()
                    beginPage()
                }

                let bg = msg.isTx
                    ? CGColor(red: 1.0, green: 0.96, blue: 0.88, alpha: 1.0)
                    : CGColor(red: 0.92, green: 0.98, blue: 0.97, alpha: 1.0)
                let bar = msg.isTx
                    ? CGColor(red: 0.88, green: 0.52, blue: 0.06, alpha: 1.0)
                    : CGColor(red: 0.06, green: 0.62, blue: 0.52, alpha: 1.0)

                ctx.setFillColor(bg)
                ctx.fill(CGRect(x: margin, y: cursorY, width: contentWidth, height: boxH))
                ctx.setFillColor(bar)
                ctx.fill(CGRect(x: margin, y: cursorY, width: 3, height: boxH))

                line.draw(in: CGRect(x: margin + 10, y: cursorY + 5, width: contentWidth - 16, height: ceil(bounds.height) + 2))
                cursorY += boxH + 6
            }
        }

        endPage()
        ctx.closePDF()
        return true
    }
}
