// The engine's package. What a surface is made of, described physically — as a glTF describes it: what a model file
// that gives a metallic or a roughness is imported as. Colours are as they are picked, not light: a shader makes them so.
// Data and nothing else: a shader takes what it needs of it by annotating its members, `[PbrMaterial("roughness")]`.

import koral.Vec2
import koral.Vec3
import koral.Vec4
import koral.engine.Choices
import koral.engine.Material
import koral.engine.Min
import koral.engine.Range
import koral.engine.Shown
import koral.engine.Texture

class PbrMaterial : Material() {
    @Shown var baseColorMap = Texture.White
    var normalMap = Texture.Normal
    var metallicRoughnessMap = Texture.White    // As glTF has it: roughness in green, metallic in blue.
    var emissiveMap = Texture.White
    var occlusionMap = Texture.White
    @Shown var baseColor = Vec4(1f, 1f, 1f, 1f)      // a: how opaque.
    @Shown @Range(0f, 1f) var metallic = 0f
    @Shown @Range(0f, 1f) var roughness = 0.5f
    @Min(0f) var emission = Vec3(0f, 0f, 0f)
    @Choices("Opaque", "Masked", "Blended") var alphaMode = 0
    @Range(0f, 1f) var alphaCutoff = 0.5f       // Masked: a texel less opaque than this is not drawn.
    var doubleSided = false
    @Min(0f) var normalScale = 1f               // How strongly the normal map tilts the surface.
    @Range(0f, 1f) var occlusionStrength = 1f   // How much of the occlusion map is taken.
    @Range(1f, 3f) var ior = 1.5f               // How strongly it bends light, and so how much it mirrors head on.
    @Range(0f, 1f) var clearcoat = 0f           // A thin clear layer over it: a car's lacquer.
    @Range(0f, 1f) var clearcoatRoughness = 0f
    @Range(0f, 1f) var transmission = 0f        // How much light goes through it. Kept for a project's own shaders: the engine's shading draws it as if it were 0.
    var uvOffset = Vec2(0f, 0f)                 // How its pictures lie on it: scaled, turned (radians), then moved.
    var uvScale = Vec2(1f, 1f)
    var uvRotation = 0f
    @Choices("Repeat", "Mirror", "Clamp") var wrapU = 0     // What is past a picture's edge.
    @Choices("Repeat", "Mirror", "Clamp") var wrapV = 0
}
