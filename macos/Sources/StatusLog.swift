import Foundation

final class StandardErrorStream: TextOutputStream {
    func write(_ string: String) {
        let path = "/tmp/fluidcursor-status.log"
        if !FileManager.default.fileExists(atPath: path) {
            try? "".write(toFile: path, atomically: true, encoding: .utf8)
        }
        if let h = FileHandle(forWritingAtPath: path) {
            h.seekToEndOfFile()
            h.write(string.data(using: .utf8) ?? Data())
            h.closeFile()
        }
    }
}

var statusLogStream = StandardErrorStream()
