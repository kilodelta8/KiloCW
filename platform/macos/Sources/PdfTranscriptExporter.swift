// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import CoreGraphics
import Foundation
import UniformTypeIdentifiers

struct ChatMessageModel: Identifiable, Equatable {
    let id: UInt64
    let isTx: Bool
    let utcTime: String
    let freqMhz: String
    let band: String
    let text: String
}

/// Native macOS PDF exporter using CoreGraphics CGPDFContext + AppKit NSAttributedString.
/// Renders the current ephemeral session's color-coded RX/TX chat transcript with UTC
/// timestamps, frequency/band metadata, and logged QSO markers cleanly across pages.
enum PdfTranscriptExporter {
    @MainActor
    static func export(
        messages: [ChatMessageModel],
        recentQsos: [QsoRecordModel],
        utcDate: String,
        stationCallsign: String,
        gridSquare: String,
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
            freqMhz: freqMhz,
            band: band,
            lockHz: lockHz
        )
        return ok ? "Exported PDF to \(url.lastPathComponent)" : "Failed exporting PDF"
    }

    private static func renderPDF(
        to url: URL,
        messages: [ChatMessageModel],
        recentQsos: [QsoRecordModel],
        utcDate: String,
        stationCallsign: String,
        gridSquare: String,
        freqMhz: String,
        band: String,
        lockHz: Float
    ) -> Bool {
        // Standard US Letter (612 x 792 pt)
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

        func beginPage() {
            pageNum += 1
            ctx.beginPDFPage(nil)
            // Flip coordinate system for top-down NSAttributedString drawing
            ctx.saveGState()
            ctx.translateBy(x: 0, y: mediaBox.height)
            ctx.scaleBy(x: 1, y: -1)
            NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)
            cursorY = margin

            // Header bar on page 1, compact continuation header on subsequent pages
            if pageNum == 1 {
                let title = NSAttributedString(string: "KiloCW — CW QSO Session Transcript", attributes: titleAttrs)
                title.draw(at: CGPoint(x: margin, y: cursorY))
                cursorY += 22

                let stationPart = stationCallsign.isEmpty ? "Station: —" : "Station: \(stationCallsign)"
                let gridPart = gridSquare.isEmpty ? "" : " (\(gridSquare))"
                let bandPart = band.isEmpty ? "" : " (\(band))"
                let metaLine = "\(stationPart)\(gridPart)  |  UTC Date: \(utcDate)  |  Freq: \(freqMhz) MHz\(bandPart)  |  Pitch: \(Int(lockHz.rounded())) Hz"
                let meta = NSAttributedString(string: metaLine, attributes: metaAttrs)
                meta.draw(at: CGPoint(x: margin, y: cursorY))
                cursorY += 16

                // Logged QSO callsign summary strip if any QSOs were logged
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

            // Divider rule
            ctx.setStrokeColor(CGColor(red: 0.78, green: 0.82, blue: 0.86, alpha: 1.0))
            ctx.setLineWidth(0.75)
            ctx.move(to: CGPoint(x: margin, y: cursorY))
            ctx.addLine(to: CGPoint(x: margin + contentWidth, y: cursorY))
            ctx.strokePath()
            cursorY += 12
        }

        func endPage() {
            let footer = NSAttributedString(
                string: "Generated by KiloCW v0.0.2-alpha (GPL-3.0-or-later)  •  Page \(pageNum)",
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

                // Subtle color-coded background strip per turn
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
