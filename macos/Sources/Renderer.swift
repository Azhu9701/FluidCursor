import Metal
import AppKit
import simd

final class FluidRenderer {
    static let maxTrailNodes = 48
    static let maxParticles = 48
    static let particleBase = 54 + maxTrailNodes * 4
    static let uniformFloats = 54 + maxTrailNodes * 4 + 1 + maxParticles * 4

    let device: MTLDevice
    let queue: MTLCommandQueue
    let pipeline: MTLRenderPipelineState
    private(set) var compileError: String?

    static func diagnose() -> String {
        guard let dev = MTLCreateSystemDefaultDevice() else { return "MTLCreateSystemDefaultDevice -> nil" }
        do {
            let lib = try dev.makeLibrary(source: kShaderSource, options: MTLCompileOptions())
            return "device ok; functions=\(lib.functionNames.joined(separator: ","))"
        } catch {
            return "compile error: \(error)"
        }
    }

    init?() {
        guard let dev = MTLCreateSystemDefaultDevice() else {
            compileError = "MTLCreateSystemDefaultDevice failed"
            return nil
        }
        guard let q = dev.makeCommandQueue() else {
            compileError = "makeCommandQueue failed"
            return nil
        }
        device = dev
        queue = q
        let opts = MTLCompileOptions()
        do {
            let lib = try dev.makeLibrary(source: kShaderSource, options: opts)
            guard let vfn = lib.makeFunction(name: "vs_main"),
                  let ffn = lib.makeFunction(name: "fs_main") else {
                compileError = "shader functions missing"
                return nil
            }
            let desc = MTLRenderPipelineDescriptor()
            desc.vertexFunction = vfn
            desc.fragmentFunction = ffn
            desc.colorAttachments[0].pixelFormat = .bgra8Unorm
            desc.colorAttachments[0].isBlendingEnabled = true
            desc.colorAttachments[0].rgbBlendOperation = .add
            desc.colorAttachments[0].alphaBlendOperation = .add
            desc.colorAttachments[0].sourceRGBBlendFactor = .one
            desc.colorAttachments[0].destinationRGBBlendFactor = .oneMinusSourceAlpha
            desc.colorAttachments[0].sourceAlphaBlendFactor = .one
            desc.colorAttachments[0].destinationAlphaBlendFactor = .oneMinusSourceAlpha
            pipeline = try dev.makeRenderPipelineState(descriptor: desc)
        } catch {
            compileError = String(describing: error)
            return nil
        }
    }

    func uniforms(snapshot: MotionSnapshot,
                  config: AppConfig,
                  theme: ThemeColors,
                  originGlobal: CGPoint,
                  drawableSize: CGSize,
                  scale: CGFloat,
                  showArrow: Bool) -> [Float] {
        var u = [Float](repeating: 0, count: FluidRenderer.uniformFloats)
        u[0] = Float(originGlobal.x)
        u[1] = Float(originGlobal.y)
        u[2] = Float(drawableSize.width)
        u[3] = Float(drawableSize.height)
        u[4] = snapshot.headX
        u[5] = snapshot.headY
        u[6] = snapshot.morph
        u[7] = snapshot.arrowAngle
        u[8] = config.arrowSize
        u[9] = config.trailWidth * 0.5 * theme.trailWidthScale
        u[10] = Float(scale)
        u[11] = showArrow ? 1 : 0
        u[12] = snapshot.clickScale
        u[13] = config.trailOpacity * theme.trailAlphaScale
        u[14] = theme.glowBoost
        let count = Swift.min(snapshot.trail.count, FluidRenderer.maxTrailNodes)
        u[15] = Float(count)
        func put(_ base: Int, _ c: SIMD4<Float>) {
            u[base] = c.x
            u[base + 1] = c.y
            u[base + 2] = c.z
            u[base + 3] = c.w
        }
        u[44] = theme.glowMode
        u[45] = config.edgeSharpness
        u[46] = clampf(snapshot.speed / Swift.max(config.morphFullSpeed * 1.6, 1.0), 0.0, 1.5)
        u[47] = config.speedTint
        let s0 = config.morphFullSpeed * 1.05
        let s1 = config.morphFullSpeed * 2.2
        u[52] = clampf((snapshot.speed - s0) / Swift.max(s1 - s0, 1.0), 0.0, 1.0) * config.slashAmount
        u[53] = snapshot.flash
        put(16, theme.arrowFill)
        put(20, theme.arrowRim)
        put(24, theme.arrowShadow)
        put(28, theme.trailCore)
        put(32, theme.trailEdge)
        put(36, theme.trailCoreEnd)
        put(40, theme.trailEdgeEnd)
        put(48, theme.trailHot)
        for i in 0..<count {
            let n = snapshot.trail[i]
            let b = 54 + i * 4
            u[b] = n.x
            u[b + 1] = n.y
            u[b + 2] = n.radius
            u[b + 3] = n.alpha
        }

        // 火花粒子
        let pb = FluidRenderer.particleBase
        let pcount = Swift.min(snapshot.particles.count, FluidRenderer.maxParticles)
        u[pb] = Float(pcount)
        for i in 0..<pcount {
            let p = snapshot.particles[i]
            let b = pb + 1 + i * 4
            u[b] = p.x
            u[b + 1] = p.y
            u[b + 2] = p.radius
            u[b + 3] = p.alpha
        }
        return u
    }

    @discardableResult
    func draw(into pass: MTLRenderPassDescriptor,
              drawable: MTLDrawable?,
              uniforms u: [Float]) -> MTLCommandBuffer? {
        guard let cmd = queue.makeCommandBuffer(),
              let enc = cmd.makeRenderCommandEncoder(descriptor: pass) else { return nil }
        enc.setRenderPipelineState(pipeline)
        u.withUnsafeBytes { raw in
            if let base = raw.baseAddress {
                enc.setFragmentBytes(base, length: u.count * MemoryLayout<Float>.size, index: 0)
            }
        }
        enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        enc.endEncoding()
        if let d = drawable {
            cmd.present(d)
        }
        cmd.commit()
        return cmd
    }
}
