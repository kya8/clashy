import Darwin
import Foundation
import Synchronization

enum Helper {
    static func compile(input: String, output: String) -> Int32 {
        do {
            let request = try JSONDecoder().decode(ConfigRequest.self, from: Data(contentsOf: URL(filePath: input)))
            let config = try Configuration.compile(request)
            try Data(config.utf8).write(to: URL(filePath: output), options: .atomic)
            return 0
        } catch {
            try? Data(error.localizedDescription.utf8).write(to: URL(filePath: output), options: .atomic)
            return 1
        }
    }
}

@MainActor
final class CoreProcess {
    private let process = Process()
    let binary: String
    private var stop_waiter: CheckedContinuation<Void, Never>?
    var is_running: Bool { process.isRunning }

    init(binary: String, files: AppFiles, log: CoreLog, tunnel: FileHandle? = nil,
         on_exit: @escaping @MainActor (CoreProcess) async -> Void) throws {
        guard FileManager.default.isExecutableFile(atPath: binary) else {
            throw ClashyError("Select Clash in the sidebar and choose a valid core executable.")
        }
        self.binary = binary
        process.currentDirectoryURL = files.core
        if let tunnel {
            process.executableURL = Bundle.main.executableURL
            process.arguments = ["--tun-core", String(getpid()), binary, files.core.path, files.config.path]
            process.standardInput = tunnel
        } else {
            process.executableURL = URL(filePath: binary)
            process.arguments = ["-d", files.core.path, "-f", files.config.path]
            process.standardInput = FileHandle.nullDevice
        }
        process.environment = ProcessInfo.processInfo.environment.filter {
            !$0.key.hasPrefix("CLASH_") && $0.key != "SAFE_PATHS"
        }
        let supervised = tunnel != nil
        process.terminationHandler = { [weak self] process in
            // An abruptly killed launcher cannot close the core's utun FD.
            // Its private process group includes the ordinary-user core.
            if supervised, process.terminationReason == .uncaughtSignal, process.processIdentifier > 1 {
                killpg(process.processIdentifier, SIGKILL)
            }
            Task { @MainActor [weak self] in
                guard let self else { return }
                stop_waiter?.resume()
                await on_exit(self)
            }
        }

        // Drain output on the pipe's queue without waking the main actor.
        let log_pipe = Pipe()
        let reader = Mutex(LogReader())
        log_pipe.fileHandleForReading.readabilityHandler = { handle in
            let bytes = handle.availableData
            let batch = reader.withLock { $0.read(bytes) }
            log.append(batch)
            if bytes.isEmpty { handle.readabilityHandler = nil }
        }
        process.standardOutput = log_pipe
        process.standardError = log_pipe
        do {
            try process.run()
        } catch {
            log_pipe.fileHandleForReading.readabilityHandler = nil
            throw error
        }
    }

    func stop() async {
        guard process.isRunning else { return }
        let force_stop = Task { [process] in
            try await Task.sleep(for: .seconds(3))
            if process.isRunning { kill(process.processIdentifier, SIGKILL) }
        }
        await withCheckedContinuation { continuation in
            stop_waiter = continuation
            process.terminate()
        }
        force_stop.cancel()
        stop_waiter = nil
    }

    @concurrent nonisolated static func compile(_ request: ConfigRequest, using files: AppFiles) async throws -> String {
        let id = UUID()
        let input = files.root.appending(path: "compile-\(id).json")
        let output = files.root.appending(path: "compile-\(id).yaml")
        defer {
            try? FileManager.default.removeItem(at: input)
            try? FileManager.default.removeItem(at: output)
        }
        try JSONEncoder().encode(request).write(to: input, options: .atomic)
        let worker = Process()
        worker.executableURL = Bundle.main.executableURL
        worker.arguments = ["--compile-config", input.path, output.path]
        worker.standardInput = FileHandle.nullDevice
        worker.standardOutput = FileHandle.nullDevice
        worker.standardError = FileHandle.nullDevice
        try worker.run()
        let deadline = ContinuousClock.now + .seconds(8)
        while worker.isRunning {
            if Task.isCancelled || ContinuousClock.now >= deadline {
                if worker.isRunning { kill(worker.processIdentifier, SIGKILL) }
                throw ClashyError("Configuration compilation exceeded its time limit or was canceled.")
            }
            try? await Task.sleep(for: .milliseconds(30))
        }
        guard let result = try? String(contentsOf: output, encoding: .utf8) else {
            throw ClashyError("The configuration compiler quit without producing a result.")
        }
        guard worker.terminationStatus == 0 else { throw ClashyError(result) }
        return result
    }
}

@MainActor
final class LoopbackPort {
    let number: UInt16
    private var handle: FileHandle?

    init() throws {
        let fd = socket(AF_INET, SOCK_STREAM, 0)
        guard fd >= 0 else { throw ClashyError("Couldn’t allocate a controller socket.") }
        handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        guard fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 else {
            throw ClashyError("Couldn’t protect the controller socket.")
        }
        var address = sockaddr_in()
        address.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        address.sin_family = sa_family_t(AF_INET)
        address.sin_addr.s_addr = in_addr_t(INADDR_LOOPBACK).bigEndian
        var size = socklen_t(MemoryLayout<sockaddr_in>.size)
        let status = withUnsafeMutablePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { pointer in
                guard bind(fd, pointer, size) == 0 else { return Int32(-1) }
                return getsockname(fd, pointer, &size)
            }
        }
        guard status == 0 else { throw ClashyError("Couldn’t reserve a local controller port.") }
        number = UInt16(bigEndian: address.sin_port)
    }

    func release() throws {
        try handle?.close()
        handle = nil
    }
}
