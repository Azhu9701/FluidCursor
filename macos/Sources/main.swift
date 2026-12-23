import AppKit

let arguments = CommandLine.arguments

if let i = arguments.firstIndex(of: "--render-preview"), i + 1 < arguments.count {
    exit(FluidPreview.run(outputPath: arguments[i + 1]))
}

if let i = arguments.firstIndex(of: "--render-themes"), i + 1 < arguments.count {
    exit(FluidPreview.runThemes(outputPath: arguments[i + 1]))
}

if let i = arguments.firstIndex(of: "--render-heat"), i + 1 < arguments.count {
    exit(FluidPreview.runHeat(outputPath: arguments[i + 1]))
}

if let i = arguments.firstIndex(of: "--render-flash"), i + 1 < arguments.count {
    exit(FluidPreview.runFlash(outputPath: arguments[i + 1]))
}

if arguments.contains("--selftest") {
    exit(FluidSelfTest.run())
}

if arguments.contains("--inputtest") {
    exit(FluidInputTest.run())
}

let app = NSApplication.shared
let delegate = AppDelegate()
delegate.demoMode = arguments.contains("--demo")
delegate.demoRealInput = arguments.contains("--real")
app.delegate = delegate
app.setActivationPolicy(.accessory)
app.run()
