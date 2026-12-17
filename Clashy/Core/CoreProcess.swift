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

    // A private pipe is held open by the UI. EOF also stops the core after a force quit.
    static func supervise(executable: String, directory: String, config: String) -> Int32 {
        let child = Process()
        child.executableURL = URL(filePath: executable)
        child.currentDirectoryURL = URL(filePath: directory, directoryHint: .isDirectory)
        child.arguments = ["-d", directory, "-f", config]
        child.environment = ProcessInfo.processInfo.environment.filter {
            !$0.key.hasPrefix("CLASH_") && $0.key != "SAFE_PATHS"
        }
        child.standardInput = FileHandle.nullDevice
        child.standardOutput = FileHandle.standardOutput
        child.standardError = FileHandle.standardError
        // waitUntilExit() polls the run loop even when the core is idle.
        let exited = DispatchSemaphore(value: 0)
        child.terminationHandler = { _ in exited.signal() }
        do {
            try child.run()
        } catch {
            try? FileHandle.standardError.write(contentsOf: Data(error.localizedDescription.utf8))
            return 1
        }
        DispatchQueue.global().async {
            _ = FileHandle.standardInput.availableData
            guard child.isRunning else { return }
            child.terminate()
            DispatchQueue.global().asyncAfter(deadline: .now() + 3) {
                if child.isRunning { kill(child.processIdentifier, SIGKILL) }
            }
        }
        exited.wait()
        return child.terminationStatus
    }
}

@MainActor
final class CoreProcess {
    private let process = Process()
    private let lifeline = Pipe()
    var is_running: Bool { process.isRunning }

    init(binary: String, files: AppFiles, log: CoreLog,
         on_exit: @escaping @MainActor (CoreProcess) async -> Void) throws {
        guard FileManager.default.isExecutableFile(atPath: binary) else {
            throw ClashyError("Select Clash in the sidebar and choose a valid core executable.")
        }
        // Drain output on the pipe's queue. Only EOF needs to notify the app model.
        let log_pipe = Pipe()
        let reader = Mutex(LogReader())
        log_pipe.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let bytes = handle.availableData
            let batch = reader.withLock { $0.read(bytes) }
            log.append(batch)
            guard bytes.isEmpty else { return }
            handle.readabilityHandler = nil
            Task { @MainActor [weak self] in
                if let self { await on_exit(self) }
            }
        }
        process.executableURL = Bundle.main.executableURL
        process.arguments = ["--supervise-core", binary, files.core.path, files.config.path]
        process.standardInput = lifeline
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
        try? lifeline.fileHandleForWriting.close()
        let deadline = ContinuousClock.now + .seconds(5)
        while process.isRunning && ContinuousClock.now < deadline {
            try? await Task.sleep(for: .milliseconds(50))
        }
        if process.isRunning { process.terminate() }
    }

    static func compile(_ request: ConfigRequest, using files: AppFiles) async throws -> String {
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

struct LoopbackPort {
    let number: UInt16
    private let handle: FileHandle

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

    func release() throws { try handle.close() }
}
