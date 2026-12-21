import Foundation
import ServiceManagement

@MainActor
enum LoginItemService {
    private static var pending: Task<Void, Error>?

    static func configureIfNeeded() -> Task<Void, Never>? {
        guard !UserDefaults.standard.bool(forKey: "ConfiguredLoginItem") else { return nil }
        let registration = enqueue(enabled: true)
        return Task {
            do {
                try await registration.value
                UserDefaults.standard.set(true, forKey: "ConfiguredLoginItem")
            } catch {
                NSLog("TailRemote login item: %@", error.localizedDescription)
            }
        }
    }

    static func setEnabled(_ enabled: Bool) async throws {
        try await enqueue(enabled: enabled).value
    }

    private static func enqueue(enabled: Bool) -> Task<Void, Error> {
        let previous = pending
        let operation = Task.detached(priority: .utility) {
            _ = await previous?.result
            let service = SMAppService.mainApp
            defer { PlatformStatusCache.shared.invalidate() }
            if enabled {
                if service.status != .enabled && service.status != .requiresApproval {
                    try service.register()
                }
            } else {
                try await service.unregister()
            }
        }
        pending = operation
        return operation
    }
}
