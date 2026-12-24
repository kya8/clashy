import AppIntents

extension RoutingMode: AppEnum {
    static let typeDisplayRepresentation: TypeDisplayRepresentation = "Routing Mode"
    static let caseDisplayRepresentations: [RoutingMode: DisplayRepresentation] = [
        .rule: "Rule", .global: "Global", .direct: "Direct",
    ]
}

struct SetSystemProxyIntent: AppIntent {
    static let title: LocalizedStringResource = "Set System Proxy"
    static let description = IntentDescription("Turn the macOS system proxy on or off. Enabling it requires a running Clash core.")

    @Dependency private var model: AppModel
    @Parameter(title: "Enabled", displayName: .init(true: "On", false: "Off"))
    var enabled: Bool

    static var parameterSummary: some ParameterSummary {
        Summary("Turn system proxy \(\.$enabled)")
    }

    @MainActor func perform() async throws -> some IntentResult {
        try await model.set_system_proxy(enabled)
        return .result()
    }
}

struct SetRoutingModeIntent: AppIntent {
    static let title: LocalizedStringResource = "Set Routing Mode"
    static let description = IntentDescription("Apply the routing mode and save it for future starts.")

    @Dependency private var model: AppModel
    @Parameter(title: "Routing Mode") var mode: RoutingMode

    static var parameterSummary: some ParameterSummary {
        Summary("Set routing mode to \(\.$mode)")
    }

    @MainActor func perform() async throws -> some IntentResult {
        try await model.set_routing_mode(mode)
        return .result()
    }
}
