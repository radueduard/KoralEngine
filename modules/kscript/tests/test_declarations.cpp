// A script's component, read from its source without running it: the public vars of a Kotlin script, laid out
// as its host lays them out, starting as they are initialised. And the engine's own package, read the same way.

#include <gtest/gtest.h>

#include <clocale>
#include <fstream>

#include <algorithm>
#include <format>

#include <cmath>
#include <cstring>
#include <string>

#include <kscript/declarations.h>

namespace {
    const kecs::FieldDescription* Field(const kscript::ScriptType& type, const std::string_view name)
    {
        for (const auto& field : type.fields)
            if (field.name == name) return &field;
        return nullptr;
    }
    float FloatAt(const kscript::ScriptType& type, const std::string_view name, const std::size_t component = 0)
    {
        const auto* field = Field(type, name);
        if (!field || type.initial.empty()) return 0.f;
        float v = 0.f;
        std::memcpy(&v, type.initial.data() + field->offset + component * 4, 4);
        return v;
    }

    constexpr const char* Lamp = R"(
        import koral.Vec3
        import koral.engine.*
        // A lamp: what it is, and a little of what it does.
        @ScriptName("Lamp")
        class LampScript : Script() {
            var color = Vec3(1f, 0.5f,
                             0.25f)
            var range: Float = 5f        /* how far: { not a brace } */
            var on = true
            var count = 0
            var exact = 2.5
            private var flicker = 3f     // the object's own
            val fixed = 1f
            val doubled get() = range * 2f
            var label: Any? = null       // a type no script keeps
            override fun update(delta: Float) { flicker += delta }
        }
        abstract class Base : Script() { var x = 0f }
        class Other { var y = 0f }
    )";
}

// Each public var, where the host puts it, typed as written or as what it starts as, and starting so; what is private,
// what is a val or a function, and what is no script, is not.
TEST(Declarations, AScriptsPropertiesAreItsComponent) {
    std::string source = Lamp;
    const std::string_view label = "            var label: Any? = null       // a type no script keeps\n";
    source.erase(source.find(label), label.size());
    const auto found = kscript::Declare(source, "Lamp.kt");
    for (const auto& problem : found.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(found.types.size(), 1u) << "the abstract one and the one that is no script are not";
    const auto& lamp = found.types.front();
    EXPECT_EQ(lamp.name, "Lamp") << "named by its ScriptName";
    ASSERT_EQ(lamp.fields.size(), 5u);
    const char* names[] { "color", "range", "on", "count", "exact" };
    const char* types[] { "vec3", "f32", "bool", "i32", "f64" };
    const std::size_t offsets[] { 0, 12, 16, 20, 24 };
    for (std::size_t i = 0; i < 5; ++i) {
        EXPECT_EQ(lamp.fields[i].name, names[i]);
        EXPECT_EQ(lamp.fields[i].type, types[i]);
        EXPECT_EQ(lamp.fields[i].offset, offsets[i]) << names[i] << ": each on its own alignment, as the host lays them out";
    }
    EXPECT_EQ(lamp.size, 32u);
    EXPECT_EQ(lamp.alignment, 8u);
    EXPECT_FLOAT_EQ(FloatAt(lamp, "color", 1), 0.5f);
    EXPECT_FLOAT_EQ(FloatAt(lamp, "color", 2), 0.25f) << "a vector made over two lines";
    EXPECT_FLOAT_EQ(FloatAt(lamp, "range"), 5.f);
    EXPECT_EQ(lamp.initial[16], std::byte { 1 }) << "on";
    double exact = 0.0;
    std::memcpy(&exact, lamp.initial.data() + 24, 8);
    EXPECT_EQ(exact, 2.5);

    // A property of a type no script can keep: the type is not declared, and that is said.
    const auto bad = kscript::Declare(Lamp, "Lamp.kt");
    EXPECT_TRUE(bad.types.empty());
    ASSERT_FALSE(bad.problems.empty());
    EXPECT_NE(bad.problems.front().find("Lamp.kt: Lamp.label is a Any?"), std::string::npos) << bad.problems.front();

    const auto unclear = kscript::Declare("class A : Script() { var at = Vec3.Zero\n var speed = 2f }");
    ASSERT_EQ(unclear.types.size(), 1u) << "a type it can tell is declared, with a field it cannot start at zero";
    ASSERT_EQ(unclear.problems.size(), 1u);
    EXPECT_NE(unclear.problems.front().find("A.at starts as 'Vec3.Zero'"), std::string::npos) << unclear.problems.front();
    EXPECT_EQ(unclear.types.front().fields[0].type, "vec3") << "a type's constant is of that type, though its value is not read";

    // An entity said to start as none is one, and starts as none: nothing to note.
    const auto entity = kscript::Declare("class Joint : Script() { var other = Entity.Null\n var kind = 0 }");
    ASSERT_EQ(entity.types.size(), 1u);
    EXPECT_TRUE(entity.problems.empty()) << entity.problems.front();
    EXPECT_EQ(entity.types.front().fields[0].type, "entity");
}

// A class with no body before a script is passed by. It was taken for the script, with the script's properties, under
// its own name: `Particle` was offered to entities and `Simulator`, which is what runs, was not known.
TEST(Declarations, AClassWithNoBodyIsNotTheScriptAfterIt) {
    const auto found = kscript::Declare(R"(
        import koral.Vec2
        import koral.engine.PerFrame
        import koral.engine.Setup

        data class Particle(
            var position: Vec2,
            var mass: Float
        )

        fun Particle.moved(by: Vec2) = Particle(position + by, mass)

        class Simulator : Setup(), PerFrame {
            var center = Vec2(0f)
            var extent = Vec2(1f)
            override fun update(delta: Float) {}
        }
    )");
    for (const auto& problem : found.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(found.types.size(), 1u);
    EXPECT_EQ(found.types.front().name, "Simulator");
    ASSERT_EQ(found.types.front().fields.size(), 2u);
    EXPECT_FLOAT_EQ(FloatAt(found.types.front(), "extent", 0), 1.f) << "one number for a vector is each of its numbers";
    EXPECT_FLOAT_EQ(FloatAt(found.types.front(), "extent", 1), 1.f);

    const auto named = kscript::Declare("class Holder(val kind: Any = Particle::class) : Script() { var x = 1f }");
    ASSERT_EQ(named.types.size(), 1u) << "`::class` starts no class";
    EXPECT_EQ(named.types.front().name, "Holder");
}

// Declared, a component is data: it starts as its source says, nothing is called on it, and it is not a script that
// runs. Registered afterwards — its host loaded it — it is the same component, and starts the same way.
TEST(Declarations, ADeclaredComponentStartsAsWrittenAndIsTheScriptsLater) {
    kecs::World world;
    kscript::Scripts scripts(world);
    auto declared = kscript::Declare("class Lamp : Script() { var range = 5f\n var speed = 0f }");
    ASSERT_EQ(declared.types.size(), 1u);
    const kecs::ComponentId id = scripts.Declare(declared.types.front());
    ASSERT_NE(id, kecs::NoComponent);
    EXPECT_FALSE(scripts.Registered("Lamp"));
    const kecs::Entity lamp = world.Create();
    world.Add(lamp, id);
    float range = 0.f;
    std::memcpy(&range, world.Get(lamp, id), 4);
    EXPECT_EQ(range, 5.f);

    // The host's own type of it: no start of its own, so the declared one's.
    kscript::ScriptType hosted;
    hosted.name = "Lamp";
    hosted.size = 8;
    hosted.alignment = 4;
    hosted.fields = { { "range", "f32", 0, 4 }, { "speed", "f32", 4, 4 } };
    int updates = 0;
    hosted.callbacks.user = &updates;
    hosted.callbacks.update = [](void* user, kecs::Entity, void*, float) { ++*static_cast<int*>(user); };
    EXPECT_EQ(scripts.Register(hosted), id);
    EXPECT_TRUE(scripts.Registered("Lamp"));
    const kecs::Entity second = world.Create();
    world.Add(second, id);
    std::memcpy(&range, world.Get(second, id), 4);
    EXPECT_EQ(range, 5.f);
    scripts.Update(0.1f);
    EXPECT_EQ(updates, 2);

    // Declared again — its source read once more — what runs it keeps running.
    EXPECT_EQ(scripts.Declare(declared.types.front()), id);
    EXPECT_TRUE(scripts.Registered("Lamp"));
}

// The engine's package: a scene's cameras, lights and sky, declared into any world.
TEST(Declarations, ThePackageIsDeclaredIntoAnyWorld) {
    const auto folder = kscript::PackageDirectory() / "scripts";
    ASSERT_TRUE(std::filesystem::is_directory(folder)) << folder;
    const auto package = kscript::DeclareFiles(folder);
    for (const auto& problem : package.problems) ADD_FAILURE() << problem;
    const auto find = [&](const std::string_view name) -> const kscript::ScriptType* {
        for (const auto& type : package.types) if (type.name == name) return &type;
        return nullptr;
    };
    for (const char* name : { "Camera", "PerspectiveCamera", "OrthographicCamera", "Light", "LocalLight", "DirectionalLight", "PointLight", "SpotLight", "Sky", "Instancer" }) {
        ASSERT_NE(find(name), nullptr) << name;
        EXPECT_TRUE(find(name)->data) << name << " is Data";
    }
    // The kinds, and what is one of each: nearest first.
    EXPECT_TRUE(find("Camera")->abstract);
    EXPECT_TRUE(find("LocalLight")->abstract);
    EXPECT_FALSE(find("PerspectiveCamera")->abstract);
    EXPECT_EQ(find("PerspectiveCamera")->kinds, std::vector<std::string> { "Camera" });
    EXPECT_EQ(find("SpotLight")->kinds, (std::vector<std::string> { "LocalLight", "Light" }));
    EXPECT_TRUE(find("Sky")->kinds.empty());
    // A kind's fields are at the front of each of it, in the same places.
    const auto& spot = *find("SpotLight");
    const auto& local = *find("LocalLight");
    ASSERT_GE(spot.fields.size(), local.fields.size());
    for (std::size_t i = 0; i < local.fields.size(); ++i) {
        EXPECT_TRUE(spot.fields[i].SameAs(local.fields[i])) << local.fields[i].name;
        EXPECT_EQ(spot.fields[i].offset, local.fields[i].offset) << local.fields[i].name;
    }

    kecs::World world;
    kscript::Scripts scripts(world);
    for (const auto& problem : kscript::DeclarePackage(scripts)) ADD_FAILURE() << problem;
    const kecs::ComponentId lamp = world.Find("PointLight");
    ASSERT_NE(lamp, kecs::NoComponent);
    const kecs::Entity entity = world.Create();
    world.Add(entity, lamp);
    const auto* range = world.Describe(lamp).FindField("range");
    ASSERT_NE(range, nullptr);
    float value = 0.f;
    std::memcpy(&value, static_cast<const std::byte*>(world.Get(entity, lamp)) + range->offset, 4);
    EXPECT_EQ(value, 5.f);
    // Declared into a world, a kind finds what is one of it — and is had by nobody itself.
    const kecs::ComponentId light = world.Find("Light"), camera = world.Find("Camera");
    ASSERT_NE(light, kecs::NoComponent);
    ASSERT_NE(camera, kecs::NoComponent);
    EXPECT_TRUE(world.Has(entity, light));
    EXPECT_TRUE(world.Has(entity, world.Find("LocalLight")));
    EXPECT_FALSE(world.Has(entity, camera));
    EXPECT_FALSE(world.Add(entity, camera));
    const kecs::Entity eye = world.Create();
    ASSERT_TRUE(world.Add(eye, world.Find("OrthographicCamera")));
    EXPECT_EQ(world.Which(eye, camera), world.Find("OrthographicCamera"));
    const auto* far = world.Describe(camera).FindField("far");
    ASSERT_NE(far, nullptr);
    std::memcpy(&value, static_cast<const std::byte*>(world.Get(eye, camera)) + far->offset, 4);
    EXPECT_EQ(value, 100.f) << "the kind's field, read from the one of it the entity has";
}

// Data: fields and nothing else, its bases' first. An abstract one is a kind; one that takes a piece is said and passed by.
TEST(Declarations, DataIsFieldsItsBasesFirstAndAbstractDataIsAKind) {
    const auto found = kscript::Declare(R"(
        abstract class Reading : Data() {
            var value = 2f
        }
        class Temperature : Reading() {
            var where = Vec3(1f, 2f, 3f)
        }
        class Ticking : Data(), PerFrame {
            var rate = 1f
            override fun update(delta: Float) {}
        }
        abstract class Mover : Setup() { var speed = 4f }
        class Runner : Mover(), PerFrame {
            var stride = 1f
            override fun update(delta: Float) {}
        }
    )", "Readings.kt");
    const auto find = [&](const std::string_view name) -> const kscript::ScriptType* {
        for (const auto& type : found.types) if (type.name == name) return &type;
        return nullptr;
    };
    const kscript::ScriptType* reading = find("Reading");
    const kscript::ScriptType* temperature = find("Temperature");
    ASSERT_NE(reading, nullptr) << "an abstract Data is a kind";
    ASSERT_NE(temperature, nullptr);
    EXPECT_TRUE(reading->abstract && reading->data);
    EXPECT_FALSE(temperature->abstract);
    EXPECT_EQ(temperature->kinds, std::vector<std::string> { "Reading" });
    ASSERT_EQ(temperature->fields.size(), 2u);
    EXPECT_EQ(temperature->fields[0].name, "value");
    EXPECT_EQ(temperature->fields[0].offset, 0u);
    EXPECT_EQ(temperature->fields[1].name, "where");
    EXPECT_EQ(temperature->fields[1].offset, 4u);
    EXPECT_EQ(find("Ticking"), nullptr) << "Data takes no pieces";
    EXPECT_TRUE(std::ranges::any_of(found.problems, [](const std::string& p) { return p.find("Ticking") != std::string::npos; }));
    // A script's abstract base is no script, but its fields are the script's, first — as a host lays them out.
    EXPECT_EQ(find("Mover"), nullptr);
    const kscript::ScriptType* runner = find("Runner");
    ASSERT_NE(runner, nullptr);
    EXPECT_FALSE(runner->data);
    EXPECT_TRUE(runner->kinds.empty()) << "only Data has kinds";
    ASSERT_EQ(runner->fields.size(), 2u);
    EXPECT_EQ(runner->fields[0].name, "speed");
    EXPECT_EQ(runner->pieces, std::vector<std::string> { "PerFrame" });

    // Declared, the kind finds what is one of it, and nothing has it itself.
    kecs::World world;
    kscript::Scripts scripts(world);
    for (const auto& type : found.types) ASSERT_NE(scripts.Declare(type), kecs::NoComponent) << type.name;
    const kecs::Entity e = world.Create();
    ASSERT_TRUE(world.Add(e, world.Find("Temperature")));
    EXPECT_TRUE(world.Has(e, world.Find("Reading")));
    EXPECT_FALSE(world.Add(e, world.Find("Reading")));
    std::string error;
    EXPECT_EQ(scripts.Register(*reading, &error), kecs::NoComponent) << "a kind is never run";
    EXPECT_FALSE(error.empty());
}

// A PassScript is read as one: its @NodeInput members of Koral's resources are inputs of its node, and
// whether it writes them; its @NodeOutput members outputs; its @NodeInput values its settings. What is unmarked is its
// own — a pipeline, a descriptor set, a count — and no port. No component.
TEST(Declarations, APassScriptsMarkedMembersAreItsPorts) {
    const auto found = kscript::Declare(R"(
        import koral.*
        import koral.engine.*
        class Blur : PassScript() {
            @NodeInput var radius = 4
            @NodeInput var source: Image? = null
            @NodeInput(writes = true) var counts: koral.Buffer? = null
            @NodeOutput lateinit var blurred: Image
            private lateinit var pipeline: ComputePipeline
            var frames = 0
            override fun initialize() {}
            override fun record(commands: CommandBuffer) {}
        }
    )");
    for (const auto& problem : found.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(found.types.size(), 1u);
    const auto& blur = found.types[0];
    EXPECT_TRUE(blur.recordsPass);
    EXPECT_FALSE(blur.makesResources);
    ASSERT_EQ(blur.fields.size(), 1u) << "its marked value; not what is its own";
    EXPECT_EQ(blur.fields[0].name, "radius");
    ASSERT_EQ(blur.resources.size(), 3u);
    EXPECT_EQ(blur.resources[0].name, "source");
    EXPECT_EQ(blur.resources[0].kind, "Image");
    EXPECT_FALSE(blur.resources[0].output);
    EXPECT_FALSE(blur.resources[0].writes);
    EXPECT_EQ(blur.resources[1].kind, "Buffer") << "named with its package";
    EXPECT_TRUE(blur.resources[1].writes);
    EXPECT_EQ(blur.resources[2].name, "blurred");
    EXPECT_TRUE(blur.resources[2].output);
}

// A ResourceScript is read as one: what it makes — each field of a resource type, with what its initialiser makes it
// with — and its other fields as settings. No component.
TEST(Declarations, AResourceScriptMakesWhatItDeclares) {
    const auto found = kscript::Declare(R"(
        import koral.engine.ResourceScript
        class Terrain : ResourceScript() {
            var seed = 7
            var scale = 4f
            val height = Image(format = "eR32_SFLOAT", width = 256, height = 128, usage = "eSampled | eStorage")
            val heightView = ImageView(image = ::height.name)
            val table = ResourceScript.Buffer(instanceCount = 64,
                                              usage = listOf("eStorage"), isPerFrame = false)
            val smooth = Sampler(minFilter = Filter.eLinear, maxAnisotropy = 4f)
            val plain = Image()
            override fun init() {}
        }
        class Spin : Script() { var speed = 0f }
    )");
    for (const auto& problem : found.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(found.types.size(), 2u);
    const auto& terrain = found.types[0];
    EXPECT_TRUE(terrain.makesResources);
    ASSERT_EQ(terrain.fields.size(), 2u) << "its settings, and none of what it makes";
    EXPECT_EQ(terrain.fields[0].name, "seed");
    std::int32_t seed = 0;
    ASSERT_GE(terrain.initial.size(), 4u);
    std::memcpy(&seed, terrain.initial.data(), 4);
    EXPECT_EQ(seed, 7) << "what it starts as, as a Script node's input is when not given";
    ASSERT_EQ(terrain.resources.size(), 5u);
    using Settings = std::vector<std::pair<std::string, std::string>>;
    EXPECT_EQ(terrain.resources[0].name, "height");
    EXPECT_EQ(terrain.resources[0].kind, "Image");
    EXPECT_EQ(terrain.resources[0].settings, (Settings { { "format", "\"eR32_SFLOAT\"" }, { "extent.x", "256" }, { "extent.y", "128" },
                                                         { "usage", "[\"eSampled\", \"eStorage\"]" } })) << "its width and height, its extent's";
    EXPECT_EQ(terrain.resources[1].kind, "ImageView");
    EXPECT_EQ(terrain.resources[1].settings, (Settings { { "image", "\"height\"" } })) << "another of the script's, by name";
    EXPECT_EQ(terrain.resources[2].settings, (Settings { { "instanceCount", "64" }, { "usage", "[\"eStorage\"]" }, { "isPerFrame", "false" } })) << "over two lines";
    EXPECT_EQ(terrain.resources[3].settings, (Settings { { "minFilter", "\"eLinear\"" }, { "maxAnisotropy", "4" } })) << "an enumeration's value, by its name";
    EXPECT_TRUE(terrain.resources[4].settings.empty()) << "one given nothing: as its node type starts";
    EXPECT_FALSE(found.types[1].makesResources) << "a script of entities makes nothing";

    // What is not understood without running it is said, and left as the node type starts it.
    const auto unclear = kscript::Declare("class A : ResourceScript() { val big = Image(width = size * 2, 16) }");
    ASSERT_EQ(unclear.types.size(), 1u);
    ASSERT_EQ(unclear.problems.size(), 2u);
    EXPECT_NE(unclear.problems[0].find("A.big's width is 'size * 2'"), std::string::npos) << unclear.problems[0];
    EXPECT_NE(unclear.problems[1].find("given by name"), std::string::npos) << unclear.problems[1];
    EXPECT_TRUE(unclear.types[0].resources[0].settings.empty());
}

// A class of conditions is no component: its @Condition(N) functions, by name, for an editor to list it among the scripts.
TEST(Declarations, AConditionsClassIsItsFunctions) {
    const auto found = kscript::Declare(R"(
        class MeshTests : Conditions() {
            companion object {
                @Condition(1) @JvmStatic
                fun hasNormals(mesh: EntityMesh): Boolean = mesh.layout.has("NORMAL")
                @Condition(2) @JvmStatic fun bright(mesh: EntityMesh, glow: Glow, least: Float): Boolean = glow.power >= least
                fun helper(x: Int): Boolean = x > 0
            }
        }
    )");
    for (const auto& problem : found.problems) ADD_FAILURE() << problem;
    EXPECT_TRUE(found.types.empty()) << "no component";
    ASSERT_EQ(found.conditions.size(), 1u);
    EXPECT_EQ(found.conditions[0].name, "MeshTests");
    EXPECT_EQ(found.conditions[0].functions, (std::vector<std::string> { "hasNormals", "bright" })) << "only those marked";
}

// What a field is kept within, as its source says — `@Range(1f, 179f)`, `@Min(0f)`, on its line or the one before — is the
// component's, for an editor; and stays so once the host registers it.
TEST(Declarations, AFieldsRangeIsWhatItsAnnotationSays) {
    const auto found = kscript::Declare(R"(
        class Lens : Script() {
            @Shown @Range(1f, 179f) var fieldOfView = 60f
            @Min(0.001f)
            @Logarithmic
            var near = 0.1f
            @Min(-1.5e1f)
            var far = 100f
            var free = 0f
        }
    )");
    for (const auto& problem : found.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(found.types.size(), 1u);
    const auto& lens = found.types.front();
    EXPECT_EQ(Field(lens, "fieldOfView")->min, 1.f);
    EXPECT_EQ(Field(lens, "fieldOfView")->max, 179.f);
    EXPECT_FLOAT_EQ(Field(lens, "near")->min, 0.001f) << "an annotation on a line of its own";
    EXPECT_FALSE(std::isfinite(Field(lens, "near")->max));
    EXPECT_TRUE(Field(lens, "near")->logarithmic) << "and two: dragged by so much of it";
    EXPECT_FALSE(Field(lens, "fieldOfView")->logarithmic);
    EXPECT_TRUE(Field(lens, "fieldOfView")->shown) << "among the few shown of it, taken apart";
    EXPECT_FALSE(Field(lens, "near")->shown);
    EXPECT_EQ(Field(lens, "far")->min, -15.f);
    EXPECT_FALSE(std::isfinite(Field(lens, "free")->min));

    // Its host says nothing of limits: the declared ones stay.
    kecs::World world;
    kscript::Scripts scripts(world);
    const kecs::ComponentId id = scripts.Declare(lens);
    kscript::ScriptType hosted;
    hosted.name = "Lens";
    hosted.size = 16;
    hosted.alignment = 4;
    hosted.fields = { { "fieldOfView", "f32", 0, 4 }, { "near", "f32", 4, 4 }, { "far", "f32", 8, 4 }, { "free", "f32", 12, 4 } };
    ASSERT_EQ(scripts.Register(hosted), id);
    const auto* kept = world.Describe(id).FindField("fieldOfView");
    ASSERT_NE(kept, nullptr);
    EXPECT_EQ(kept->min, 1.f);
    EXPECT_EQ(kept->max, 179.f);
}

// A Material is data and nothing else: a kind of what a drawn thing is made of. Its pictures (Textures) come first,
// each a shared reference that starts as the picture it names, then its other fields as any script's; a choice of so
// many is a whole number with names.
TEST(Declarations, AMaterialIsAKindOfWhatThingsAreMadeOf) {
    const auto found = kscript::Declare(R"(
        class Toon : Material() {
            var tint = Vec4(1f, 0.5f, 0.25f, 1f)
            var ramp = Texture("@textures/ramp.png")
            @Range(1f, 8f) var bands = 3
            @Choices("Opaque", "Masked", "Blended") var alphaMode = 0
            var normals = Texture.Normal
        }
    )", "Toon.kt");
    for (const auto& problem : found.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(found.types.size(), 1u);
    const auto& toon = found.types.front();
    EXPECT_TRUE(toon.material);
    EXPECT_FALSE(toon.makesResources);
    ASSERT_EQ(toon.fields.size(), 5u);
    EXPECT_EQ(toon.fields[0].name, "ramp") << "the pictures first, as they are written";
    EXPECT_EQ(toon.fields[1].name, "normals");
    for (int i : { 0, 1 }) {
        EXPECT_EQ(toon.fields[i].type, "Image");
        EXPECT_EQ(toon.fields[i].size, kscript::TextureSize);
        EXPECT_EQ(toon.fields[i].offset, i * kscript::TextureSize);
    }
    EXPECT_EQ(toon.fields[2].name, "tint");
    EXPECT_EQ(toon.fields[2].offset, 2 * kscript::TextureSize);
    ASSERT_EQ(toon.textures.size(), 2u);
    EXPECT_EQ(toon.textures[0], (std::pair<std::string, std::string> { "ramp", "@textures/ramp.png" }));
    EXPECT_EQ(toon.textures[1], (std::pair<std::string, std::string> { "normals", "$normal" }));
    EXPECT_FLOAT_EQ(FloatAt(toon, "tint", 1), 0.5f);
    const auto* bands = Field(toon, "bands");
    ASSERT_NE(bands, nullptr);
    EXPECT_EQ(bands->min, 1.f);
    const auto* mode = Field(toon, "alphaMode");
    ASSERT_NE(mode, nullptr);
    EXPECT_EQ(mode->choices, (std::vector<std::string> { "Opaque", "Masked", "Blended" }));

    // A Texture is a material's: a script keeps none.
    const auto script = kscript::Declare("class S : Script() { var picture = Texture.White }", "S.kt");
    EXPECT_TRUE(script.types.empty());
    EXPECT_FALSE(script.problems.empty());
}

// The engine's package has its two kinds, given apart from the scripts' components.
TEST(Declarations, ThePackagesMaterialsArePbrAndBlinnPhong) {
    kecs::World world;
    kscript::Scripts scripts(world);
    std::vector<kscript::ScriptType> materials;
    for (const auto& problem : kscript::DeclarePackage(scripts, &materials)) ADD_FAILURE() << problem;
    EXPECT_EQ(world.Find("PbrMaterial"), kecs::NoComponent) << "a material is made a component by what keeps its pictures";
    ASSERT_EQ(materials.size(), 2u);
    EXPECT_EQ(materials[0].name, "BlinnPhongMaterial");
    EXPECT_EQ(materials[1].name, "PbrMaterial");
}

// A script is a Setup with the pieces it takes: its fields are its component as a Script's were, and
// what it implements of a piece is no field.
TEST(Declarations, ASetupWithItsPiecesIsAScript) {
    const auto found = kscript::Declare(R"(
        class Spin : Setup(), PerFrame, FixedStep {
            var speed = 2f
            var angle = 0f
            override fun update(delta: Float) { angle += speed * delta }
            override fun fixedUpdate(step: Float) {}
        }
        abstract class Base : Setup() { var ignored = 0f })");
    ASSERT_EQ(found.types.size(), 1u);
    EXPECT_EQ(found.types[0].name, "Spin");
    EXPECT_EQ(found.types[0].fields.size(), 2u);
    EXPECT_FLOAT_EQ(FloatAt(found.types[0], "speed"), 2.f);
    EXPECT_EQ(found.types[0].pieces, (std::vector<std::string> { "PerFrame", "FixedStep" }));
    EXPECT_TRUE(found.problems.empty());
}

// A property initialised to text is text, whatever the text: an address has dots in it, which a number has, and
// an empty string has nothing to go by. Read as a number, the first was a Double; the second was no type at all.
TEST(Declarations, APropertyOfTextIsText) {
    const auto folder = std::filesystem::temp_directory_path() / "koral-declarations-text";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "Connection.kt") << R"(import koral.engine.Setup
import koral.engine.PerFrame

class Connection : Setup(), PerFrame {
    var address = "127.0.0.1"
    var nothing = ""        // nothing yet: `this` and "that" in a comment are no matter
    var port = 27015
    private val handlers = HashMap<String, MutableList<(Int, ByteArray) -> Unit>>()
    val ready: Boolean get() = port != 0
    override fun update(delta: Float) {}
    fun listen(topic: String, handler: (from: Int, message: ByteArray) -> Unit) { handlers.getOrPut(topic) { mutableListOf() }.add(handler) }
}
)";
    const auto declared = kscript::DeclareFiles(folder);
    for (const auto& problem : declared.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(declared.types.size(), 1u);
    std::string fields;
    for (const auto& field : declared.types[0].fields) fields += field.name + ":" + field.type + " ";
    EXPECT_EQ(fields, "address:string nothing:string port:i32 ");
    EXPECT_EQ(declared.types[0].texts.at("address"), "127.0.0.1");
    EXPECT_FALSE(declared.types[0].texts.contains("nothing")) << "it starts empty, as text not said does";
}

// What a field starts as is read as its source writes it, whatever the C locale says a number is. A JVM, started for a
// project's scripts, sets it from the environment: in one whose decimals are commas, 0.25f read as 0 — every
// collider of the physics module a point, every damping none — and everything fell through the floor.
TEST(Declarations, AStartingNumberIsReadTheSameInAnyLocale) {
    const std::string was = std::setlocale(LC_NUMERIC, nullptr);
    bool commas = false;
    for (const char* locale : { "ro_RO.utf8", "ro_RO.UTF-8", "de_DE.utf8", "de_DE.UTF-8", "fr_FR.utf8", "fr_FR.UTF-8" })
        if (std::setlocale(LC_NUMERIC, locale)) { commas = true; break; }
    if (!commas) GTEST_SKIP() << "no locale here writes its decimals with a comma";
    const auto folder = std::filesystem::temp_directory_path() / "koral-declarations-locale";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "Collider.kt") << "import koral.Vec3\nimport koral.engine.Data\n\nclass Collider : Data() {\n    var radius = 0.25f\n"
                                              "    var damping = 0.01\n    var halfExtents = Vec3(0.5f, 1.5f, 2.5f)\n}\n";
    const auto declared = kscript::DeclareFiles(folder);
    std::setlocale(LC_NUMERIC, was.c_str());
    for (const auto& problem : declared.problems) ADD_FAILURE() << problem;
    ASSERT_EQ(declared.types.size(), 1u);
    const auto& type = declared.types[0];
    const auto at = [&](const std::string_view name) -> const kecs::FieldDescription& { return *std::ranges::find(type.fields, name, &kecs::FieldDescription::name); };
    float radius = 0.f, half[3] {};
    double damping = 0.0;
    std::memcpy(&radius, type.initial.data() + at("radius").offset, sizeof radius);
    std::memcpy(&damping, type.initial.data() + at("damping").offset, sizeof damping);
    std::memcpy(half, type.initial.data() + at("halfExtents").offset, sizeof half);
    EXPECT_FLOAT_EQ(radius, 0.25f);
    EXPECT_DOUBLE_EQ(damping, 0.01);
    EXPECT_FLOAT_EQ(half[0], 0.5f);
    EXPECT_FLOAT_EQ(half[2], 2.5f);
}
