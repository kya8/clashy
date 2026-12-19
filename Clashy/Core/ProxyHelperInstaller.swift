import Foundation
import Security

enum ProxyHelperAction: String, Sendable {
    case install, update, remove

    var prompt: String {
        switch self {
        case .install: "Clashy wants to install its privileged proxy helper."
        case .update: "Clashy wants to update its privileged proxy helper."
        case .remove: "Clashy wants to remove its privileged proxy helper."
        }
    }
}

// Serialize AppleScript execution off the main actor while macOS prompts.
actor ProxyHelperInstaller {
    static let shared = ProxyHelperInstaller()

    static var script_url: URL? {
        Bundle.main.url(forResource: "manage", withExtension: "sh", subdirectory: "ProxyHelper")
    }

    func perform(_ action: ProxyHelperAction) throws {
        guard let url = Self.script_url else { throw ClashyError("This build doesn’t include the proxy helper installer.") }
        let data = try Data(contentsOf: url)
        var running: SecCode?
        var code: SecStaticCode?
        guard SecCodeCopySelf([], &running) == errSecSuccess, let running,
              SecCodeCheckValidity(running, [], nil) == errSecSuccess,
              SecCodeCopyStaticCode(running, [], &code) == errSecSuccess, let code,
              SecCodeValidateFileResource(code, "Resources/ProxyHelper/manage.sh" as CFString, data as CFData, []) == errSecSuccess,
              let source = String(data: data, encoding: .utf8) else {
            throw ClashyError("Clashy couldn’t verify the proxy helper installer. Reinstall the signed app and try again.")
        }

        // Pass the verified bytes by value. Never reopen a writable script path
        // as root, or interpolate a bundle path into AppleScript source.
        let requirement = try ProxyHelperIdentity.requirement(for: ProxyHelperIdentity.identifier)
        let arguments = [source, url.lastPathComponent, action.rawValue, String(getuid()), Bundle.main.bundlePath, requirement]
        let event = NSAppleEventDescriptor(
            eventClass: AEEventClass(kCoreEventClass), eventID: AEEventID(kAEOpenDocuments),
            targetDescriptor: nil, returnID: AEReturnID(kAutoGenerateReturnID),
            transactionID: AETransactionID(kAnyTransactionID)
        )
        let parameters = NSAppleEventDescriptor.list()
        for argument in arguments {
            parameters.insert(NSAppleEventDescriptor(string: argument), at: 0)
        }
        event.setDescriptor(parameters, forKeyword: AEKeyword(keyDirectObject))
        guard let script = NSAppleScript(source: """
            on open argv
                set cmd to "exec /bin/sh -c"
                repeat with arg in argv
                    set cmd to cmd & " " & quoted form of (arg as text)
                end repeat
                do shell script cmd with prompt "\(action.prompt)" with administrator privileges
            end open
            """) else { throw ClashyError("Couldn’t prepare the proxy helper installer.") }
        var error: NSDictionary?
        guard (script.executeAppleEvent(event, error: &error) as NSAppleEventDescriptor?) != nil else {
            if error?[NSAppleScript.errorNumber] as? Int == Int(userCanceledErr) { return }
            let message = error?[NSAppleScript.errorMessage] as? String
            throw ClashyError(message ?? "macOS couldn’t run the proxy helper installer.")
        }
    }
}
