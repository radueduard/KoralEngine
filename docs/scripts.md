# Scripts

A script is a Kotlin class added to entities. Its public vars are a component: data the engine keeps, shows in
the inspector, saves with the scene and carries across a reload. Every script is a **Setup** — initialised once,
switched on and off, gone — and takes the **pieces** of what else it does: **PerFrame** to be called every frame,
**FixedStep** on the game's steady step, **BeforeDraw** before the frame is drawn. Only what it takes is ever called on
it.

```kotlin
class Spin : Setup(), PerFrame {
    var speed = 0f                  // in the inspector, in the file, kept across a reload
    var angle = 0f
    private var frames = 0          // this run's only

    override fun update(delta: Float) { angle += speed * delta }
}
```

## What is called, and when

| | Function | When |
|---|---|---|
| Setup | `initialize` | Before anything else is called on it while the scene plays. Once. |
| Setup | `onEnabled` | It was switched on, or added switched on. |
| FixedStep | `fixedUpdate(step)` | A steady step of the game: 0 to 8 times a frame. |
| PerFrame | `update(delta)` | Once a frame, while it is switched on. |
| PerFrame | `lateUpdate(delta)` | After every script's update. Optional: a PerFrame need not have one. |
| BeforeDraw | `prepare` | After the updates and before the passes — in the editor, played or not. |
| Setup | `onDisabled` | It was switched off, or is about to go while on. |
| Setup | `onDestroyed` | It is about to go: removed, or its entity destroyed. |

Before each call the fields hold what the engine has, and after it the engine has what they hold. A method
may change the world: create and destroy entities, add and remove components, itself included.

A script that throws is logged once for each kind of call, and the other scripts carry on.

An entity running a script is given a tag for each piece the script takes — `PerFrame`, `FixedStep`, `BeforeDraw` —
which a graph's Filter can ask for, and which goes when no script of the entity's takes that piece any more. The tags
are worked out again from the scripts, so a scene's file does not hold them.

A script written before Setup derives from `Script` (or `GraphicsScript`, for `prepare`) and overrides the hooks it
uses — `onCreated`, `start`, `update`... It still runs, with only what it overrides called; a new one is a Setup.

## Generators

A script that takes **MeshGenerator** makes its entity's mesh. Its public fields are what the mesh is made of, and
its `initialize(MeshWriter)` writes it — positions, normals, UVs, tangents or attributes of its own, by semantic, and
its triangles. It is given only the writer, never the world: what it makes is of its fields alone.

```kotlin
class Pyramid : Setup(), MeshGenerator {
    @Range(0.1f, 10f) var height = 1f
    override fun initialize(mesh: MeshWriter) {
        mesh.positions(floatArrayOf(-0.5f, 0f, -0.5f, 0.5f, 0f, -0.5f, 0.5f, 0f, 0.5f, -0.5f, 0f, 0.5f, 0f, height, 0f))
        mesh.indices(intArrayOf(0, 4, 1, 1, 4, 2, 2, 4, 3, 3, 4, 0, 0, 1, 2, 0, 2, 3))
    }
}
```

Added to an entity, it is that entity's procedural mesh: the entity's `Mesh` holds what it made
(`$script/gen/Pyramid/<what it was made of>`), so a Filter `with Mesh` finds it as it finds any other. It is made
again whenever its fields change — dragged in the inspector, set while the scene plays, or not playing at all — and
every entity with the same fields shares one mesh, made once. What was made is kept in the project's
`.koral/cache/meshes`: a scene opened before its scripts are compiled, or where they cannot be run, still has it.

A script that takes **ImageGenerator** makes a picture of its entity's material the same way: its
`initialize(ImageWriter)` sizes the picture and writes its texels, and the material field its `into` names
(`baseColorMap` unless it says) holds it — made again when its fields change, shared by every entity of the same
fields, kept in `.koral/cache/images`. A picture a compute shader makes is a graph's Image, which a material's picture
field can hold as it is.

A field that `initialize` reads takes **`@Reinitialize`**. While the scene plays, when something
other than the script changes it — the inspector, another script — the script starts over: it is switched off and
destroyed, and a new object is made with the entity's fields as they are and started as if it had just been added.
So what it holds in private goes with the old object, and what it allocates in `initialize` it lets go of in
`onDestroyed`. A change the script makes itself does nothing, and neither does a change while the scene is not playing:
it starts from the new value when it next plays. Only what is marked counts, so a `g` that `update` reads stays out of it.

In the editor, an entity's Mesh offers the project's mesh generators beside its meshes, as *Pyramid (procedural)*:
picked, the entity is given that generator, and it makes the mesh. **Save the generator**, in the inspector, writes the
generator with its fields as they are to `assets/generators/<name>.kgen`; dropped on another entity from the Assets
panel, that one is given the generator and **follows the file**, as an entity follows a Material asset: the fields set
in the `.kgen`'s inspector reach every entity that follows it, the one it was saved from among them, but for what an
entity has set itself. A scene opened has what the file says now.

## Fields

| | |
|---|---|
| Numbers | `Float`, `Double`, `Int`, `Long` |
| True or false | `Boolean` |
| Vectors | `Vec2`, `Vec3`, `Vec4` |
| Others | `Mat4`, `Quat`, `Entity` |
| Text | `String` |

A public `var` of one of these is a field of the component's. A private one is the object's own: it lasts while the
script runs and is gone on a reload, and a `val` is no field. A public `var` of any other type is an error when the
scripts load, which names it.

A new component starts as its class initialises its fields: the engine reads the scripts' sources for it
(`kscript::Declare`), so it does whether or not anything runs them. A number, true or false, and a vector,
quaternion or matrix made of numbers (`Vec3(1f, 0.5f, 0f)`), and text in quotes (`"hello"`), are understood; anything else
starts at zero, and the editor's notes say so. The same reading is how an editor whose scripts are not running yet
knows its scripts' components: to give an entity one, and to offer a node of it.

An `Entity` field is another entity of the scene for the script to use: it starts as none (`Entity.Null`, whatever
it is said to start as), and is set in the inspector — chosen from the scene's entities, or an entity dragged there
from the scene tree. A prefab keeps what one of its entities holds of another: each instance's holds its own.

A number field can say what it is kept within: `@Range(1f, 179f)` or `@Min(0f)` (`koral.engine.Range`,
`koral.engine.Min`), on the field's line or the line before; and `@Logarithmic`, that it is dragged by so much of what it is — a distance, an intensity, a size; and
`@Shown`, that it is among the few of its component on the node when the graph takes the component apart (an
Unbundle of a ForEach's Bundle of it) — a component none of whose fields says so shows them all. It is read
from the source with the rest, and the inspector's drag boxes — and a Script node's `field.<name>` inputs — keep to it,
dragged or typed; for a vector, each of its numbers. Nothing is checked as
the script runs: a script can set a field to anything.

```kotlin
@Range(1f, 179f) var fieldOfView = 60f
@Min(0f) @Logarithmic var intensity = 1f
```

## The engine's package

Every project has the engine's own components as well, in `packages/koral/scripts`. They are
[Data](#data) — what a light does is the graph's, through a ForEach of it — and are compiled with a project's own,
so a script reads one as it reads its own: `world.read<PointLight>(entity)!!.range`. `kengine_package_directory()` says where the package is; `KORAL_ENGINE_PACKAGE` in the environment
moves it.

```
Camera (kind)              near, far
├─ PerspectiveCamera       fieldOfView
└─ OrthographicCamera      height
Light (kind)               color, intensity
├─ DirectionalLight
└─ LocalLight (kind)       range
   ├─ PointLight
   └─ SpotLight            innerAngle, outerAngle
Sky, Instancer
Material (see Materials)   PbrMaterial, BlinnPhongMaterial
```

`Camera`, `Light` and `LocalLight` are kinds: no entity has one itself, and a query for one finds every entity that has
what derives from it — `world.with("Camera")`, a graph's Entity node of `Camera` — its fields read from whichever that is.
A scene, object or prefab saved when a `Camera` was one component (with `orthographic` saying which) loads as the
`PerspectiveCamera` or `OrthographicCamera` it was.

## Data

A class that derives from `Data` is structured data and nothing else: its public vars are a component, shown on an
entity, saved with the scene and set from a script by name, as a script's are — but nothing is called on it, no host
runs it, and it takes no pieces (one that says `PerFrame` is said in the Problems, and is no component). The engine
reads it from its source, so it needs no runtime: a project of Data alone needs no Java. What it is for
is the graph's, which reads it.

```kotlin
abstract class Reading : Data() {         // a kind
    @Min(0f) var value = 1f
}
class Temperature : Reading() {
    var where = Vec3(0f, 0f, 0f)
}
```

A class derives from another of a project's, or of the package's: the base's fields come first, in the same places
in each of what derives from it — as the host lays them out. An **abstract** Data is a **kind**: nobody has a
`Reading` itself (adding one is refused), but every entity with a `Temperature` is one, `world.with("Reading")` finds
it, and `world.fieldJson(entity, "Reading", "value")` reads the value from its Temperature. A script's own abstract bases
(`abstract class Mover : Setup()`) give their fields the same way, but are no kind. `world.read<T>` and `world.write`
take a Data as they take a script.

## Materials

A material kind is a class that derives from `Material` — a [Data](#data) of its own: what a drawn thing is made of. Its
public fields are a component, shown on an entity as a script's are, saved with the scene and set from a script by
name (`world.set(entity, "PbrMaterial", "roughness", 0.2f)`). Nothing is called on it. Besides a script's field types,
it has pictures: a `Texture` field, which starts as the picture it is given — `Texture("@textures/ramp.png")`, or a texel,
`Texture.White`, `Texture.Black`, `Texture.Normal`.

```kotlin
class Toon : Material() {
    var ramp = Texture("@textures/ramp.png")
    var tint = Vec4(1f, 1f, 1f, 1f)
    @Range(1f, 8f) var bands = 3
    @Choices("Hard", "Soft") var edge = 0               // a whole number, shown by name
}
```

The engine's package has two: `PbrMaterial` (base colour, metallic, roughness, emission, a clear coat, how its pictures are laid on it: what a glTF describes) and
`BlinnPhongMaterial` (diffuse, specular, shininess: what an OBJ, or an FBX's Phong, describes). A project's are found
with its scripts.

Each kind is also a Slang module of its name, written into the project's `cache/shaders` (or, with no project, the
user's temporary folder) whenever the kind is declared: a struct of it — a picture as its bindless index, true or false
as a `uint`, a field of no GPU form (`Entity`) left out and said — and the attribute a shader takes one of its fields by,
`[Toon("tint")]`. `import koral_materials;` imports every kind there is.

### Shading

What a kind looks like is a Slang module of the same name with `Shading` after it, built on the two interfaces of
`koral_shading`: `IKoralMaterial` says how a kind's fields are read at a point of a surface, and what that gives is an
`IKoralShading`, which holds what was read and answers light (`Reflected`, `Ambient`, `Emitted`, `Opacity`).
`PbrMaterialShading` (GGX over Lambert) and `BlinnPhongMaterialShading` are the engine's, reading into `koral_shadings`' `KoralPbr` and `KoralBlinnPhong`. A shader gets the lit colour with one call:

```slang
import PbrMaterialShading;

const KoralSurface surface = KoralSurfaceAt(world, normal, uv, smooth);     // normals, and how to read a picture
const float3 lit = KoralLit(material, surface, camera, KoralLightBuffers(directional, points, spots, counts), ambient);
```

`camera` is a `KoralCamera` — the lit graph's `camera data` is one, or `KoralCamera(eye)` knows only where it is.
The environment is optional: anything `IKoralEnvironment`, such as the sky's `KoralAmbientLight` (the lit graph's `ambient light`)
or a `KoralCubeEnvironment`. Lights are a buffer of each kind, as the Lights function lays them out, or any
`IKoralLights`. Shadows are a last, optional argument: anything
`IKoralShadows`, which says how much of each light reaches the point. The result is light, not yet tone mapped
(`KoralDisplay` shows it). The library's modules are in [shaders.md](shaders.md).

A project's kind `Toon` is shaded by `shaders/ToonShading.slang`. It extends the generated struct:

```slang
module ToonShading;
__exported import koral_shading;
__exported import Toon;

public struct ToonLit : IKoralShading { /* its values, and the four answers */ };
public extension Toon : IKoralMaterial {
    public typealias Shading = ToonLit;
    public ToonLit Read(KoralSurface at) { /* the fields, pictures read */ }
};
```

`Shading` can be `KoralPbr` or `KoralBlinnPhong` instead, to read a kind of your own into the engine's function. The
editor finds the module by its name, and draws the kind's small pictures and its material viewer through it; a kind
without one says so in the viewer, whose **Write its shading** starts one.

## The scene from a script

`world` is the scene the script is in:

```kotlin
val bullet = world.create("Bullet")
world.add(bullet, "Mover")                               // a script, by its class name
world.set(bullet, "Mover", "speed", 12f)                 // a field, by name
world.setResource(bullet, "blur", "target", "canvas")    // a pipeline's component: a node's output

for (enemy in world.with("Enemy")) {                     // every entity with a component, or a tag
    val script = world.read<Enemy>(enemy)!!              // another entity's script, as an object
    script.health -= 1f
    world.write(enemy, script)
}
world.buffer("light camera")?.write(matrix)              // what a node made: a Koral Buffer, an Image
```

Every entity has a name, a place in the hierarchy and a transform, which are the world's own and not
components:

```kotlin
world.setParent(wheel, car)                              // it stays where it is in the world
world.setPosition(wheel, Vec3(1f, 0.5f, 0f))             // relative to the car
world.setRotation(wheel, Vec3(0f, 0f, 90f))              // degrees, about X, Y and Z
world.setOrientation(wheel, turned)                      // or a Quat, kept as given: for a turn integrated each step
val placed = world.worldMatrix(wheel)                    // the car's transform, and its own
for (child in world.childrenOf(car)) { ... }             // in order; world.roots is the top
val found = world.find("Wheel")
```

A model is put in the scene from a script as the editor puts one there: the entity for the whole at once, and what the
file holds under it once it is read, a frame or more later (`world.placeModel("characters/hero.glb")`,
from the project's assets; a parent may be given). A model with clips has an `Animator` on that
entity; what it plays is its fields:

```kotlin
val hero = world.placeModel("characters/hero.glb")
// ... once world.has(hero, "Animator"):
world.set(hero, "Animator", "clip", "Run")              // faded into over its `fade` seconds
world.set(hero, "Animator", "clip", "@moves/run.fbx")   // another file's, for the same skeleton
world.set(hero, "Animator", "speed", 1.5f)
val done = world.fieldJson(hero, "Animator", "time").toFloat() >= world.fieldJson(hero, "Animator", "length").toFloat()
```

A skinned part's joints are entities under the whole, which the Animator moves each frame: `world.jointsOf(part)`
lists them in the skin's order. A script that turns some of them over the clip — an arm reaching for
something — does it in its `lateUpdate`, after the Animator; one that poses all of them itself (a ragdoll's) switches
the Animator off first (`world.setEnabled(hero, "Animator", false)`).

### Many entities, one script

A script on each of thousands of entities is a call into the JVM each, every frame: fine for a few
hundred, most of the frame for tens of thousands. One script that moves them all is two calls a frame however many
there are — the transforms of many at once, three floats an entity, in the order the entities are given:

```kotlin
class Spinner : Setup(), PerFrame {
    var speed = 90f
    private var cubes: Entities? = null              // where the engine reads them: made once, given each frame
    private var rotations = FloatArray(0)            // kept, so that a frame makes nothing new

    override fun update(delta: Float) {
        val cubes = cubes ?: Entities.of(world.childrenOf(entity)).also { cubes = it }
        rotations = world.rotationsOf(cubes, rotations)
        for (i in 1 until rotations.size step 3) rotations[i] += speed * delta     // about Y
        world.setRotations(cubes, rotations)
    }
}
```

`positionsOf`, `rotationsOf`, `scalesOf` and `setPositions`, `setRotations`, `setScales` (from C, `kecs_rotations` and the rest). `orientationsOf` and `setOrientations` are the rotations as
quaternions, four floats an entity, x, y, z, w (from C, `kecs_orientations`): what a simulation that
integrates rotations writes back, with nothing lost to Euler angles. One not alive reads as the identity. An entity no longer alive reads as zeros (a scale as ones)
and is not set; the setters say how many were.

What each has of its own stays a component, read and written the same way: a field of many at once, its numbers one
entity's after another — `world.floatsOf(cubes, "SpinSpeed", "degreesPerSecond", speeds)`, `setFloats`, and `intsOf`
and `setInts` for whole numbers and true or false (1 and 0); `world.fieldWidth` says how many numbers the field is an
entity (1 for a Float, 3 for a Vec3, 16 for a Mat4). From C, `kecs_field_floats` and the rest. One without the component reads as zeros and is not set,
and what is set is marked changed — a Filter grouped by it sees it.

`worldMatricesOf` is where many are in the world, sixteen floats an entity, column by column (from C,
`kecs_world_matrices`).

What an entity has, as a whole: `world.componentsOf(entity)` its components by name, `world.fieldsOf("PointLight")` a
type's fields, and `world.entityJson(entity, skip)` the entity as JSON — `{ "name": ..., "components": { "<component>":
{ "<field>": value } } }`, each field as `fieldJson` reads it, but the components in `skip`. `world.setEntityJson(entity,
json)` makes another entity so: its name, the components it lacks added, every field set; a type this world has not is
passed over. What changed since: `world.currentTick` goes up each frame, and `world.changedTicksOf(entities, ignoring)` is
the newest tick any of each entity's components was written at, but those in `ignoring`. From C, `kecs_components_of`, `kengine_entity_json`,
`kengine_entity_set_json`, `kecs_current_tick`, `kecs_changed_ticks`. A server's entities are sent so, and made again on its
clients (the Network module).

A script that is only data — fields, and no function of its own — is called for nothing and looked at by nothing each
frame: such a component on thousands of entities costs nothing until something reads it.

```kotlin
class SpinSpeed : Setup() { var degreesPerSecond = 90f }      // a speed each, in the inspector

// in the script that turns them, each frame:
speeds = world.floatsOf(cubes, "SpinSpeed", "degreesPerSecond", speeds)
rotations = world.rotationsOf(cubes, rotations)
for (i in 0 until cubes.size) rotations[i * 3 + 1] += speeds[i] * delta
world.setRotations(cubes, rotations)
```

A script sees what it does by drawing it: `world.debug` (from C, `kengine_debug` and Koral's
`koral_debug_*`) is the scene's debug lines — `line`, `arrow`, `point`, `box`, `sphere`, `capsule` and the rest, outlined
or filled, for the frame or for a `duration`. They are drawn over the editor's Scene panel, played or not, and by a
DebugDraw node of the scene's own graph (`koral-play`); the Game panel shows none, as it shows no gizmo. Drawn in
`update`, a shape lasts the frame. `fixedUpdate` runs 0 to 8 times a frame, so a shape drawn there flickers: draw
in `update` what is to be seen every frame, or give it a duration.

```kotlin
override fun update(delta: Float) {
    for (contact in contacts) {
        world.debug.point(contact.position, 0.05f, DebugStyle(color = Vec4(1f, 0f, 0f, 1f), onTop = true))
        world.debug.arrow(contact.position, contact.position + contact.normal * 0.3f)
    }
}
```

`image` draws a picture among them, on four corners — or, in a `logicSpace`, between two — behind the fills and lines
of its space. It takes an Image, or a 2D ImageView of one to say which level and layer (a view starts with all of them:
`setBaseArrayLayer(1).setArrayLayerCount(1)` is one layer), and a Sampler when linear and clamped is not what is wanted.
The image needs `eSampled` among its usage: a graph's Image says so in its `usage`, for nothing is wired to it from
here. A script's numbers reach it through a Buffer and a CopyBufferToImage, and a buffer is reached by index with
`asArray`, which holds nothing open and can be kept for as long as the node's buffer is:

```kotlin
import koral.asArray

data class Texel(val red: Byte, val green: Byte, val blue: Byte, val alpha: Byte)

override fun update(delta: Float) {
    val texels = world.buffer("fluid bytes") ?: return
    texels.asArray<Texel>()[index] = Texel(-1, 0, 0, -1)            // each index a copy of its own: a whole picture is one write
    texels.close()

    val picture = world.image("fluid debug") ?: return
    world.debug.logicSpace(16f, 9f) {
        image(Vec2(1f, 1f), Vec2(15f, 8f), picture, nearest)
        for (p in particles) circle(p.position, 0.05f)
    }
    picture.close()                                                 // the handle: the graph keeps the image
}
```

The pass that draws the shapes is not told of the image, so nothing orders the two: a copy that is scheduled after it
shows a frame later.

A script that is steered reads the window's keys and mouse: `input.isKeyHeld(Key.eW)`,
`input.isMouseButtonHeld(MouseButton.eRight)`, `input.mousePositionDelta`, `input.mouseScrollDelta`.
`world.viewportSize` is how big, in pixels, the window is
that `input.mousePosition` is from the top-left of: with the camera's matrices, a ray of the cursor into the scene.
In the editor it is the Game panel's: while the pointer is over it, or it was the
last thing clicked.

`world.set` takes whatever the field is — a number, true or false, a vector, a `Quat` or a `Mat4`, an
`Entity`, a node's id for a resource, or null:
`world.set(cube, "Color", "color", Vec3(1f, 0.5f, 0f))`.

### Meshes of a script's own

`world.meshes` makes meshes of any attributes — the usual ones, or a script's own, which a shader reads by the
same name (`float wind : WIND`) — in the vertex buffers the script says:

```kotlin
val blade = world.meshes.create("blade", 3, listOf(
    MeshAttribute.floats("POSITION", 3, positions),
    MeshAttribute.floats("WIND", 1, sway),
), indices, "POSITION; WIND")                            // a buffer to each ';' — null: all in one
world.meshes.give(grass, blade)                          // "$script/blade": what its Mesh holds

val cube = world.meshes.read("\$cube")                   // any mesh's numbers, read back from the device
val windy = world.meshes.withAttributes("\$cube", "windy cube", listOf(MeshAttribute.floats("WIND", 1, FloatArray(cube.vertexCount))))
val bare = world.meshes.withoutAttributes("@tree.gltf#0", "bare tree", "TANGENT", "BITANGENT")
```

A mesh is called `$script/<name>`; made again under the same name, every entity that held it holds the new one.
Script meshes are not saved with the scene: a script makes them when it runs. From C: `kengine_mesh_create`, `kengine_mesh_with_attributes`,
`kengine_mesh_without_attributes`, `kengine_mesh_attribute` (see `koral_engine.h`).

## Before the frame is drawn

A script that takes `BeforeDraw` makes what the graph's passes take and nothing else makes. Its `prepare` runs after
every update and before anything is drawn, so what it writes is what this frame's passes read. The usual
case is a buffer node the script fills:

```kotlin
class LightCamera : Setup(), BeforeDraw {
    var reach = 10f
    override fun prepare() {
        val light = world.read<DirectionalLight>(entity) ?: return
        world.buffer("light camera")?.write(cameraOf(light, reach))      // sixteen floats
    }
}
```

The graph has a Buffer node called `light camera`, wired to the `param.light` of the shadow and the lit
pipelines. Nothing in the graph says how the matrix is made: the script does. Ask for the buffer each time,
because a node that is built again makes another.

Koral's matrices are stored a column after another and Slang reads a row after another, so a shader given
one multiplies with the vector first: `mul(float4(position, 1.0), light.viewProjection)`.

## An interface over the game

A script shows an interface — a HUD, a menu — over the game with `world.setContent { }`, in Compose (`koral.compose`:
`Box`, `Row`, `Column`, `Text`, `Button`, modifiers): drawn wherever the game is seen — the player's window, the
editor's Game panel, not the editor's own view of the scene — over everything the scene draws, laid out in that
place's size, and given its keys and mouse. While the pointer is over it, `world.input.interfaceWantsMouse` says so, and
a script that steers by the mouse leaves it be. What it shows is built again from the state it reads, as Compose does:
keep what changes in `mutableStateOf` and set it from `update`.

```kotlin
class Hud : Setup(), PerFrame {
    private val health = mutableStateOf(100f)
    private var shown: GameInterface? = null
    override fun update(delta: Float) {
        if (shown == null) shown = world.setContent { Text("Health %.0f".format(health.value)) }
        health.value = world.fieldJson(player, "Player", "health").toFloat()
    }
    override fun onDestroyed() { shown?.close() }      // taken away with the script
}
```

Scripts are compiled with Compose's compiler plugin, so a script's `@Composable` functions are its own; the Gradle
build the editor writes for a code editor applies it too. From C, `kengine_interface_show(document, ui, compose, user)`
shows a koral-ui `KuiUi*` (a `kui::Ui`), `compose(user)` called first each frame, and `kengine_interface_hide` takes it
away before it goes.

`koral-play --frames N --screenshot <file.ppm>` writes the window as it was shown last, interface and all.

## Scripts that make resources

A `ResourceScript` makes resources and fills them on the CPU as they are made: a noise, a table a shader looks up, the
numbers a simulation starts from, and the views and samplers that go with them. No entity has one. A **Script** node of
the graph names it, and gives each resource it declares as an output, by its field's name (see [kgraph](kgraph.md)).
The editor offers a Script node of each among the nodes to add, by the script's name.

```kotlin
class Ramp : ResourceScript() {
    var step = 1f                   // the Script node's input: given there, or wired

    // What it makes: the Script node's outputs, table, rows, rowsView and smooth.
    val table = Buffer(instanceCount = 64, usage = "eStorage")
    val rows = Image(format = "eR32_SFLOAT", width = 4, height = 8, usage = "eSampled | eStorage | eTransferDst")
    val rowsView = ImageView(image = ::rows.name)
    val smooth = Sampler(minFilter = "eLinear", magFilter = "eLinear")

    override fun init() {
        for (i in 0 until table.bytes.capacity() / 4) table.bytes.putFloat(i * 4, i * step)
        for (y in 0 until rows.height) for (x in 0 until rows.width) rows.bytes.putFloat((y * rows.width + x) * 4, y * step)
    }
}
```

What it makes are its public vals of `Image`, `Buffer`, `ImageView`, `BufferView` and `Sampler` — `ResourceScript`'s
own, not Koral's — each given, by name, what it is made with: the inputs a node of its kind has. `width`, `height` and
`depth` are an image's extent; flags are one string, `"eSampled | eStorage"`; an enumeration's value is its name,
`"eR32_SFLOAT"`; a view names what it is of, `::rows.name`. What is not given is as a
node of that kind starts: an Image of 512 by 512, sampled and copyable. The Script node can say otherwise of any of
it: `rows.format`, `rows.extent.x`, `table.instanceCount`, or a resource wired into a view's `rowsView.image`.
The editor reads them from the source, so they are written as they are — a constant, not worked out — and one not
understood is said, and left as the node starts it.

Its public vars are its settings: they are the Script node's inputs, `field.<name>`, and start as the
source says. `init` is called once each time what it makes is made, with every image and buffer it makes of nothing else
of its own as it was made, zeros to begin with: an image's `width`, `height`, `depth`, `layers`, `format` and
`texelBytes`, and its first level's texels, a layer after another, a row after another from the top (the smaller
levels are made from it); a buffer's every byte. `bytes` is a little-endian `ByteBuffer`
of them, there while `init` runs: after it, asking for them throws. A new object is
made for each fill, so nothing is left over from the last.

It runs when what it makes is made, and again whenever it is made again: a size changed, a field of the node changed,
the script was edited and loaded. A script that throws leaves the node failed, saying what was thrown. From C:
`kengine_resource_script_register`, with what it makes as `KengineScriptResource`s, and
`kengine_resource_script_unregister`.

## Scripts that are passes

A **PassScript** is a pass written as [Koral](https://radueduard.github.io/Koral/)
is: it makes its pipelines and resources with Koral's builders, and records its commands into Koral's own
`CommandBuffer`. Nothing in it is the engine's but what makes it a node. A **ScriptPass** node of the graph names it
(see [kgraph](kgraph.md)); it is no component, and no entity has it.

- **`initialize`** makes what it records with — `Image.Builder()`, `Buffer.Builder()`,
  `Framebuffer.Builder()`, `Shader.Builder()`, `ComputePipeline.Builder()`, `GraphicsPipeline.Builder()`,
  `DescriptorSet.Builder(…)` — once its inputs are set.
- **`record(commands)`** records the frame's pass: binds, push constants, dispatches,
  renderings and draws, fills, copies, clears, blits — any command Koral's command buffer has.
- **`prepare`**, if it has one, runs each frame on the scene's thread before the pass is recorded:
  where the `world` is read.
- **`destroy`**, if it has one, lets go of what else it holds when its node is built again or goes.

Its members are the node's ports by what they are marked:

- **`@NodeInput`** on a resource of Koral's — `Image`, `Buffer`, `ImageView`, `BufferView`,
  `Sampler`, `Framebuffer`, `Mesh`, `Shader`, `RayGeometry`, `RayScene`, `ComputePipeline`, `GraphicsPipeline`,
  `RayTracingPipeline` — is an input of the node, by the member's name, to wire. It is set before `initialize`, a Koral
  object of the script's own (a handle onto what the graph made), or null when nothing is wired. One the pass writes
  says so, `@NodeInput(writes = true)`: what it only reads is read.
- **`@NodeInput`** on a value — a number, a bool, a vector, a colour — is a setting of the node, given there or wired.
  It is set before `initialize`, and again each frame before `prepare`.
- **`@NodeOutput`** on a resource is what the node gives, for what comes after to use: a Blit of its
  picture, a copy of its buffer, another ScriptPass. Its `initialize` makes it.

What is unmarked is the script's own: its pipelines, its descriptor sets, its counters.

```kotlin
import koral.*
import koral.engine.NodeInput
import koral.engine.NodeOutput
import koral.engine.PassScript

class Painter : PassScript() {
    @NodeInput var rounds = 3
    @NodeOutput lateinit var picture: Image
    @NodeOutput lateinit var sums: Buffer

    private lateinit var target: Framebuffer
    private lateinit var triangles: GraphicsPipeline
    private lateinit var adding: ComputePipeline

    override fun initialize() {
        picture = Image.Builder().setFormat(ImageFormat.eRGBA8_UNORM).setExtent(UVec2(256u, 256u))
            .setUsage(ImageUsage.eColorAttachment, ImageUsage.eSampled, ImageUsage.eTransferSrc).build()
        target = Framebuffer.Builder().addColor(Framebuffer.ColorAttachment(view = picture.view(), clear = ClearColor(0f, 0f, 1f, 1f))).build()
        triangles = GraphicsPipeline.Builder()
            .setVertexShader(Shader.Builder().setEntryPoint("triangle", "vertexMain").getOrBuild())
            .setFragmentShader(Shader.Builder().setEntryPoint("triangle", "fragmentMain").getOrBuild())
            .setFramebuffer(target).build()
        adding = ComputePipeline.Builder().setComputeShader(Shader.Builder().setEntryPoint("accumulate", "computeMain").getOrBuild()).build()
        sums = Buffer.Builder().setSize(256).setUsage(BufferUsage.eStorage, BufferUsage.eTransferSrc, BufferUsage.eTransferDst).build()
    }

    override fun record(commands: CommandBuffer) {
        commands.fillBuffer(sums, IntArray(64) { 1 })
        repeat(rounds) {
            commands.bindComputePipeline(adding).bind("sums", sums)
                .pushConstant("round", it.toUInt()).pushConstant("count", 64u).dispatch(1)
        }
        commands.beginRendering(target).bindGraphicsPipeline(triangles).draw(3).endRendering()
    }
}
```

**Its life.** Each ScriptPass node is an object of the class of its own: made, given its inputs and initialized as the
node is built — again when the script is saved, when what it is wired changes, or when a value does. The object before
is let go once no frame records it: its `destroy` is called, then every Koral resource it holds is closed (Koral keeps
what the GPU is still using until it is done). So `initialize` can make what it needs as its inputs are now — an image
the size of the one it is wired, a pipeline for the framebuffer it is given.

**Its thread.** `record` is called on whichever thread the frame graph records the pass on, alongside other passes. It
uses only what the object holds; the world is read in `prepare`, which is on the scene's thread.

**Among the graph's passes.** What it is wired is said to the frame graph as read (or read and written), and what it
gives as written: the pass is ordered among the others by them, as any pass is. Within the pass, Koral's command buffer
puts what is needed between its own commands — a dispatch that writes what the next one reads, a rendering into an
image a copy then reads.

**What goes wrong.** A throw in `initialize`, or a port of a type that is not one of Koral's resources, fails the node,
saying why. A throw in `record`, or a command Koral refuses — a push constant of the wrong type, a draw with nothing
bound — is said on the node (its note) and logged once while it goes on the same; the pass does nothing that frame, and
the frame goes on. An input a pass reads must be a resource the graph has made for good: an Image, a Buffer, a
pipeline, a Framebuffer — or a ScreenFramebuffer, to draw into the window — and not one of the frame's own transient
images.

The editor offers a ScriptPass node of each PassScript among the nodes to add, and makes one from File, New script.
From C: `kengine_pass_script_register`, with its ports as `KenginePassPort`s (`name`, Koral's `type`, `output`,
`writes`) and `KenginePassScriptCallbacks`: `initialize` is given a borrowed `KoralResource*` for each input and
returns one for each output, `record` a `KoralCommandBuffer*` — the frame's command buffer, for Koral's C interface.

## Conditions

A class that derives from `Conditions` holds tests a graph's ForEach or Filter keeps an entity by: each named in the
node's `conditions` as `<Class>.<function>`, and picked there from a list. A condition is a static function marked
`@Condition(N)`, in a `companion object` with `@JvmStatic` or in an `object`, that returns a Boolean.
Its first N arguments are the entity's components — `EntityMesh` for its Mesh (its `layout`, a `MeshLayout`), a
script's Data class, or a script — and choosing it requires them; the rest are its inputs, each an input on the node,
`<Class>.<function>.<argument>`: a number, a Boolean, a String, a vector, a `MeshLayout` (wired from a pipeline's or a
Primitive's `layout`), a list of strings, or a component of a script's to compare with (a Bundle of one, wired).

```kotlin
class MeshTests : Conditions() {
    companion object {
        @Condition(1) @JvmStatic
        fun hasAttributes(mesh: EntityMesh, required: MeshLayout): Boolean = required.isSubsetOf(mesh.layout)

        @Condition(2) @JvmStatic
        fun bright(mesh: EntityMesh, glow: Glow, least: Float): Boolean = glow.power >= least
    }
}
```

A condition reads nothing but its arguments: the graph asks again only when one of its components changes or an input's
value does, and remembers the answer otherwise — so it costs nothing while the scene stands still. An input is one value
a frame, not each entity's. A default the function gives an input is not seen by the engine:
an input starts at zero, empty or false until the node says. A condition that throws is said once, and
keeps nothing. The engine has one of its own, `HasAttributes` (a Mesh with every attribute its `required` has). Its
arguments come to it through the C API, `kengine_condition_register`: its components as JSON of their fields, a mesh as
its layout.

## Running a project with scripts

`koral-editor` and `koral-play` run a project's scripts themselves, inside their own process: open a project, and
its scripts are compiled and run on its scenes. No other program is started, and there is nothing to set up.

What runs them is a JVM, started in the program the first time a project needs it and kept until the program ends
(`khost::Scripts`). Another project opened from the File menu has its own scripts run in the same one. They call the
engine's C interface — the program's own copy of the engine, which it exports (`kengine-capi`), not a library loaded
beside it.

Scripts are the `.kt` files in the project's `scripts` folder, with the engine's package's. They are
compiled in the process, by Kotlin's own compiler (`kotlin-compiler-embeddable`), on a thread of its own so that
the editor carries on as they compile: into the project's `.koral/cache/kotlin`, where a build of the sources as
they are is loaded at once the next time the project is opened. The build puts the engine's Kotlin layer and what it
runs on in `kotlin/lib` beside the programs, and the compiler in `kotlin/compiler`; `koral.engine.Embedded` is what
the program calls. The JVM is looked for in `jre/` beside the program (one shipped with it), then
`KORAL_ENGINE_JAVA_HOME`, `JAVA_HOME`, and the JDK the engine was built with: Java 25 or later. There is no Gradle
build: a project is its folder.

The engine ran scripts in C# as well once. It does not now: a `.cs` file left in a project's `scripts` folder is run
by nothing, and the Problems panel says so.

When the scripts cannot be run — no Java, the engine's layer not built — the project opens all the same,
its scripts' components as data, and the Problems panel says why.

## Editing while it runs

Save a script and it is loaded again without the scene stopping. The data is the engine's, so it stays:

- A field that keeps its **name and type** keeps its value on every entity.
- A new field, or one whose type changed, starts at zero. A removed one is gone.
- A script that had started is not started again.
- A script whose class is gone stops being called. Entities keep its data, for when it is back.
- Scripts that **do not compile change nothing**. The ones running carry on and the errors are logged.

Each build goes into a folder of its own, its classes loaded through a class loader of their own that goes with them
once they are replaced; what was running carries on until the build is done. What an object held in private goes with
it. A `koral.engine.ScriptHost` made by a program of its own can instead be given `--sources` with a `compile` command
to run, or watch a classes folder an IDE writes.

## From C, or another language

`koral_engine.h` is what the Kotlin layer is written on: entities and components by handle, a node's resource
as a `KoralResource*`, and a script type registered as a size, a list of fields and a struct of function
pointers. `modules/kengine/tests/test_capi.cpp` uses nothing else.

## Not yet

- **Lists and resources as fields.** A script reaches a resource through `world`, by node id. Text is a field
  (`String`): the engine's own text where the field is, read into the script before each call and written back after.
- **A PassScript draws with its pipelines as their nodes made them.** What a Draw node sets for its draws — depth
  test, culling, blending constants, stencil — is the pipeline node's to say for a PassScript's; a rendering clears or
  loads its colour and depth alike, and stores both. On a page of the fixed step, what it says once a frame is recorded
  for each step.
- **A ResourceScript runs only with its project's scripts**, as every script does: until they are compiled, or
  where they cannot be run, what it makes is made with nothing in it, and its node says so.
- **Scripts run only while the scene plays** in the editor (Play, in the Scene panel): nothing is created, enabled
  or started before then — a `BeforeDraw`'s `prepare` alone runs as the scene is edited, for what is drawn — and
  what they made is gone on Stop.
- **The inspector follows a script ten times a second**, while the scene plays and the entity is picked: a
  field changed every frame is seen at that rate, not every frame.
- **A project's first compile takes a couple of seconds.** Opened by `koral-editor` or `koral-play`, a project with
  scripts has the JVM started at once and Kotlin's compiler run once on nothing, on its own thread, while the window and
  the scene are made (`khost::Scripts::WarmUp`): FluidSimulation's first compile, from no build, went from 3.5 s to 2.1 s.
  Its scripts run once it is done, and a project opened again with its scripts as they were loads the last build at once.
- **Java is found, unless shipped.** `kotlin/` is beside the programs in a build. Configured with
  `-DKORAL_ENGINE_SHIP_RUNTIMES=ON`, the build also puts a JRE of its JDK (`jlink`) in `jre/`, which khost looks in
  first: a machine with no Java runs a project's scripts. Without it, Java is found where it is installed.
- **Scripts are looked at between frames**: an editor that is not in front draws few, so a script saved from
  another program is compiled a little later than it would be.
- **An edit is always a load**: no change is made to the code that runs, so an object's private state is not kept over
  one, however small.
- **A script named like an existing plain component** takes that component over — a kind too: a project's own `Light` script is the `Light` from then on, and the package's lights are no longer found by that name. In a host's build, a class named as one of the package's is two of one name, and does not compile.
- **A light's kind starts each of what derives from it the same**: a field starts as its class says, so `PointLight` and `SpotLight` start white, of intensity 1 and range 5, as `Light` and `LocalLight` say. An object (the Point Light's, the Spot Light's) gives its own.
