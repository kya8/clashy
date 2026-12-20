import AppKit
import SwiftUI

struct OverwriteSourceEditor: NSViewRepresentable {
    @Binding var source: String
    let mode: OverwriteMode

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeNSView(context: Context) -> NSScrollView {
        let scroll = NSTextView.scrollableTextView()
        let editor = scroll.documentView as! NSTextView
        editor.isRichText = false
        editor.allowsUndo = true
        editor.font = .monospacedSystemFont(ofSize: 12, weight: .regular)
        editor.isAutomaticQuoteSubstitutionEnabled = false
        editor.isAutomaticDashSubstitutionEnabled = false
        editor.isAutomaticTextReplacementEnabled = false
        editor.isAutomaticSpellingCorrectionEnabled = false
        editor.isContinuousSpellCheckingEnabled = false
        editor.textContentStorage?.delegate = context.coordinator
        editor.string = source
        editor.textStorage?.delegate = context.coordinator
        return scroll
    }

    func updateNSView(_ scroll: NSScrollView, context: Context) {
        let editor = scroll.documentView as! NSTextView
        let coordinator = context.coordinator
        let changed_format = coordinator.parent.mode != mode
        coordinator.parent = self
        editor.isEditable = context.environment.isEnabled
        guard let storage = editor.textStorage else { return }
        let range = NSRange(location: 0, length: storage.length)
        if editor.string != source {
            // Keep Insert Example separate from typing on either side of it.
            editor.breakUndoCoalescing()
            editor.insertText(source, replacementRange: range)
            editor.breakUndoCoalescing()
        } else if changed_format {
            storage.edited(.editedAttributes, range: range, changeInLength: 0)
            editor.textLayoutManager?.textViewportLayoutController.layoutViewport()
        }
    }

    @MainActor
    final class Coordinator: NSObject, @MainActor NSTextStorageDelegate, @MainActor NSTextContentStorageDelegate {
        var parent: OverwriteSourceEditor

        init(_ parent: OverwriteSourceEditor) { self.parent = parent }

        func textStorage(_ storage: NSTextStorage, didProcessEditing edits: NSTextStorageEditActions,
                         range: NSRange, changeInLength delta: Int) {
            guard edits.contains(.editedCharacters), parent.source != storage.string else { return }
            parent.source = storage.string
        }

        func textContentStorage(_ storage: NSTextContentStorage, textParagraphWith range: NSRange) -> NSTextParagraph? {
            guard let text = storage.textStorage else { return nil }
            let syntax = parent.mode == .yaml ? Syntax.yaml : Syntax.javascript
            return syntax.paragraph(text.attributedSubstring(from: range))
        }
    }
}

// Color only the paragraphs TextKit requests, leaving the source and undo history untouched.
@MainActor
private struct Syntax {
    static let yaml = Syntax([
        (#"(?<!\S)#.*"#, .secondaryLabelColor),
        (#"(?<![^\s,{])[^\s:,{}\[\]]++(?=:\s|:$)"#, .systemBlue),
        (#""(?:\\.|[^"\\])*"?|'(?:''|[^'])*'?"#, .systemRed),
        (#"(?<!\S)[&*!][^\s,\[\]{}]+"#, .systemPurple),
        (#"(?<![^\s:,\[])(?i:true|false|null|~)(?=$|[\s,\]}])"#, .systemPurple),
        (#"(?<![^\s:,\[])[+-]?\d+(?:\.\d+)?(?=$|[\s,\]}])"#, .systemIndigo)
    ])

    static let javascript = Syntax([
        (#"//.*|/\*.*?(?:\*/|$)"#, .secondaryLabelColor),
        (#""(?:\\.|[^"\\])*"?|'(?:\\.|[^'\\])*'?|`(?:\\.|[^`\\])*`?"#, .systemRed),
        (#"""
        (?x:\b(?:
            async|await|break|case|catch|class|const|continue|debugger|default|delete|do|else|
            export|extends|false|finally|for|from|function|get|if|import|in|instanceof|let|new|
            null|of|return|set|static|super|switch|this|throw|true|try|typeof|undefined|var|void|while|with|yield
        )\b)
        """#, .systemPurple),
        (#"\b(?:0[xX][\da-fA-F]+|\d+(?:\.\d+)?(?:[Ee][+-]?\d+)?)\b"#, .systemIndigo),
        (#"\b[a-zA-Z_$][\w$]*+(?=\h*[(:])"#, .systemBlue)
    ])

    private let pattern: NSRegularExpression
    private let colors: [NSColor]

    private init(_ rules: [(String, NSColor)]) {
        // Each alternative captures one token, so strings and comments take precedence over keywords.
        pattern = try! NSRegularExpression(pattern: rules.map { "(\($0.0))" }.joined(separator: "|"))
        colors = rules.map(\.1)
    }

    func paragraph(_ text: NSAttributedString) -> NSTextParagraph? {
        let range = NSRange(location: 0, length: text.length)
        let matches = pattern.matches(in: text.string, range: range)
        guard !matches.isEmpty else { return nil }
        let result = NSMutableAttributedString(attributedString: text)
        for match in matches {
            if let index = colors.indices.first(where: { match.range(at: $0 + 1).location != NSNotFound }) {
                result.addAttribute(.foregroundColor, value: colors[index], range: match.range)
            }
        }
        return NSTextParagraph(attributedString: result)
    }
}
