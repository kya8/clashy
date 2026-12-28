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
    private let pid: pid_t
    private let log_pipe = Pipe()
    private var exit_source: DispatchSourceProcess?
    let binary: String
    private var stop_waiter: CheckedContinuation<Void, Never>?
    var is_running: Bool { exit_source != nil }

    init(binary: String, files: AppFiles, log: CoreLog, tunnel: FileHandle? = nil,
         on_exit: @escaping @MainActor (CoreProcess) async -> Void) throws {
        guard FileManager.default.isExecutableFile(atPath: binary) else {
            throw ClashyError("Select Clash in the sidebar and choose a valid core executable.")
        }
        self.binary = binary
        let writer = log_pipe.fileHandleForWriting
        pid = try Self.spawn(binary, files: files, output: writer.fileDescriptor, tunnel: tunnel)
        try? writer.close()

        // Drain output on the pipe's queue without waking the main actor.
        let reader = Mutex(LogReader())
        log_pipe.fileHandleForReading.readabilityHandler = { handle in
            let bytes = handle.availableData
            let batch = reader.withLock { $0.read(bytes) }
            log.append(batch)
            if bytes.isEmpty { handle.readabilityHandler = nil }
        }
        // Reap on the same queue that sends stop signals, before the PID can be reused.
        let source = DispatchSource.makeProcessSource(identifier: pid, eventMask: .exit, queue: .main)
        exit_source = source
        source.setEventHandler { [self] in
            while waitpid(pid, nil, 0) == -1 && errno == EINTR {}
            exit_source?.cancel()
            exit_source = nil
            stop_waiter?.resume()
            Task { await on_exit(self) }
        }
        source.activate()
    }

    private static func spawn(_ binary: String, files: AppFiles, output: Int32, tunnel: FileHandle?) throws -> pid_t {
        func check(_ error: Int32) throws {
            if error != 0 { throw POSIXError(POSIXErrorCode(rawValue: error) ?? .EIO) }
        }

        var actions: posix_spawn_file_actions_t?
        try check(posix_spawn_file_actions_init(&actions))
        defer { posix_spawn_file_actions_destroy(&actions) }
        func map_descriptor(_ fd: Int32, to target: Int32) throws {
            // dup2(fd, fd) leaves FD_CLOEXEC set on macOS.
            if fd == target {
                try check(posix_spawn_file_actions_addinherit_np(&actions, fd))
            } else {
                try check(posix_spawn_file_actions_adddup2(&actions, fd, target))
            }
        }
        try check(posix_spawn_file_actions_addchdir(&actions, files.core.path))
        try check(posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0))
        try map_descriptor(output, to: STDOUT_FILENO)
        try map_descriptor(output, to: STDERR_FILENO)
        if let tunnel {
            // Only the child gets the utun socket at the descriptor named in its config.
            try map_descriptor(tunnel.fileDescriptor, to: TunSession.descriptor)
        }

        var attrs: posix_spawnattr_t?
        try check(posix_spawnattr_init(&attrs))
        defer { posix_spawnattr_destroy(&attrs) }
        var signals = sigset_t()
        sigaddset(&signals, SIGTERM)
        try check(posix_spawnattr_setsigdefault(&attrs, &signals))
        try check(posix_spawnattr_setflags(&attrs, Int16(POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGDEF)))

        let args = [binary, "-d", files.core.path, "-f", files.config.path].map { strdup($0) } + [nil]
        let env = ProcessInfo.processInfo.environment.filter {
            !$0.key.hasPrefix("CLASH_") && $0.key != "SAFE_PATHS"
        }.map { strdup("\($0.key)=\($0.value)") } + [nil]
        defer {
            for value in args { free(value) }
            for value in env { free(value) }
        }
        guard !args.dropLast().contains(nil), !env.dropLast().contains(nil) else { throw POSIXError(.ENOMEM) }
        var child: pid_t = 0
        try check(posix_spawn(&child, binary, &actions, &attrs, args, env))
        return child
    }

    func stop() async {
        guard is_running else { return }
        let force_stop = Task {
            try await Task.sleep(for: .seconds(3))
            if is_running { kill(pid, SIGKILL) }
        }
        await withCheckedContinuation { continuation in
            stop_waiter = continuation
            kill(pid, SIGTERM)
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
