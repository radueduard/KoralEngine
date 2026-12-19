// What a graph does when something in it is wrong, or there is nothing in it: it says so, where it is, and the rest runs
// on. And graphs no one would make, made at random, which are to be told what is wrong with them and never to crash.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include <kecs/json.h>
#include <kgraph/catalog.h>
#include <kgraph/scene.h>

#include "support.h"

namespace {
    using support::Frame;
    using support::GraphScene;
    using support::Size;
    using kgraph::Value;

    class RobustTest : public ::testing::Test {
    protected:
        void SetUp() override {
            if (!support::App()) GTEST_SKIP() << "no Vulkan device: " << support::Reason();
            GraphScene::withWorld = true;
            scene = support::App()->OpenOffscreen<GraphScene>({ .title = "robust", .extent = { Size, Size } });
            ASSERT_NE(scene, nullptr);
        }
        void TearDown() override {
            if (scene) { support::App()->Close(*scene); Frame(); }
        }
        static kgraph::Graph Canvas()
        {
            kgraph::Graph graph;
            graph.Add("canvas", "Image").Set("format", "eRGBA8_UNORM").Set("extent", Value::List { Size, Size })
                .Set("usage", Value::List { "eColorAttachment", "eTransferSrc", "eTransferDst", "eSampled" });
            graph.Add("canvas view", "ImageView").Wire("image", "canvas");
            graph.Add("target", "Framebuffer").Set("color[0].name", "color").Wire("color[0].view", "canvas view");
            graph.Add("screen", "Screen");
            graph.Add("triangles", "GraphicsPipeline").Set("vertex.module", "triangle").Set("vertex.entry", "vertexMain")
                .Set("fragment.module", "triangle").Set("fragment.entry", "fragmentMain").Wire("framebuffer", "target");
            graph.Add("draw", "Draw").Wire("pipeline", "triangles").Set("vertexCount", 6);
            graph.Add("show", "Blit").Wire("source", "canvas").Wire("destination", "screen");
            return graph;
        }
        [[nodiscard]] bool Green() const { const auto p = scene->Pixel(16, 16); return p.x < 8 && p.y > 247 && p.z < 8; }
        GraphScene* scene = nullptr;
    };

    /** Every function there is: the engine's, and those of its modules. */
    std::map<std::string, std::shared_ptr<const kgraph::Graph>> EveryFunction()
    {
        std::map<std::string, std::shared_ptr<const kgraph::Graph>> functions;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(support::OfficialModules().parent_path())) {
            if (entry.path().extension() != ".kfunc") continue;
            std::ifstream in(entry.path(), std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            auto graph = std::make_shared<kgraph::Graph>();
            kecs::json::Value file;
            std::string error;
            const std::string written = text.str();
            EXPECT_TRUE(kecs::json::Parse(written, file, error)) << entry.path() << ": " << error;
            const auto* inner = file.Find("graph");
            EXPECT_TRUE(kgraph::Graph::FromJson(inner ? inner->raw : written, *graph, error)) << entry.path() << ": " << error;
            functions[entry.path().stem().string()] = graph;
        }
        return functions;
    }

    kgraph::Port Gives(const kgraph::PortKind kind, const char* type) { return { "out", kind, type, false, {}, nullptr }; }
}

// The one rule of what a wire may carry: an editor's, a check's and the runtime's.
TEST(Misfit, AWireGoesWhereWhatItCarriesIsTaken) {
    using enum kgraph::PortKind;
    const auto fits = [](const kgraph::Port& from, const kgraph::Port& to) { return kgraph::Misfit(from, to).empty(); };
    EXPECT_TRUE(fits(Gives(eValue, "number"), Gives(eValue, "vector"))) << "each of its members";
    EXPECT_TRUE(fits(Gives(eValue, "number"), Gives(eValue, "bool")));
    EXPECT_TRUE(fits(Gives(eValue, "list"), Gives(eValue, "matrix"))) << "sixteen numbers";
    EXPECT_TRUE(fits(Gives(eValue, "list"), Gives(eValue, "number"))) << "a list of one";
    EXPECT_TRUE(fits(Gives(eValue, "matrix"), Gives(eValue, "value")));
    EXPECT_TRUE(fits(Gives(eResource, "ImageView"), Gives(eResource, "Image")));
    EXPECT_TRUE(fits(Gives(eResource, "Anything"), Gives(eValue, "number")));
    EXPECT_FALSE(fits(Gives(eValue, "matrix"), Gives(eValue, "number")));
    EXPECT_FALSE(fits(Gives(eValue, "string"), Gives(eValue, "vector")));
    EXPECT_FALSE(fits(Gives(eResource, "Image"), Gives(eResource, "ImageView")));
    EXPECT_FALSE(fits(Gives(eResource, "Image"), Gives(eResource, "Buffer")));
    EXPECT_FALSE(fits(Gives(eResource, "Image"), Gives(eValue, "number")));
    EXPECT_EQ(kgraph::Misfit(Gives(eResource, "Image"), Gives(eResource, "Buffer")), "it takes a Buffer, and is given an Image");
}

// No wire in what comes with the engine is one an editor would not draw.
TEST(Misfit, EveryWireOfTheEnginesFunctionsFits) {
    std::size_t looked = 0;
    for (const auto& [name, graph] : EveryFunction())
        for (const auto& node : graph->nodes)
            for (const auto& [input, given] : node.inputs) {
                if (!given.link) continue;
                const auto* source = graph->Find(given.link->node);
                const auto* from = source ? kgraph::FindType(source->type) : nullptr;
                const auto* to = kgraph::FindType(node.type);
                if (!from || !to || to->name.starts_with("Function") || from->name.starts_with("Function")) continue;     // (an edge takes what its kind says)
                const auto out = std::ranges::find(from->outputs, given.link->output, &kgraph::Port::name);
                const auto in = std::ranges::find(to->inputs, input, &kgraph::Port::name);
                if (out == from->outputs.end() || in == to->inputs.end()) continue;
                ++looked;
                EXPECT_EQ(kgraph::Misfit(*out, *in), "") << name << ": " << given.link->node << " to " << node.id << "." << input;
            }
    EXPECT_GT(looked, 100u);
}

// What is wired to what cannot take it is said where it is, with what it is wired from.
TEST_F(RobustTest, AWireOfTheWrongKindIsSaidByBothItsEnds) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    graph.Add("sixteen", "Slice").Set("first", 0).Set("count", 16).Set("of", Value::List { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 });
    graph.Add("layered", "Image").Set("extent", Value::List { 4, 4 }).Wire("arrayLayers", "sixteen");
    runtime.Set(graph);
    ASSERT_FALSE(runtime.Status("layered")->ok);
    EXPECT_EQ(runtime.Status("layered")->error, "'arrayLayers' takes a number, and is given a matrix, by 'sixteen'");
    EXPECT_TRUE(runtime.Status("draw")->ok) << "and nothing else";

    // A function's input says what it takes, and the call is told.
    auto scaled = std::make_shared<kgraph::Graph>();
    scaled->Add("x", "FunctionInput").Set("name", "x").Set("kind", "eNumber");
    scaled->Add("twice", "Multiply").Wire("a", "x").Set("b", 2);
    scaled->Add("result", "FunctionOutput").Set("name", "result").Set("kind", "eNumber").Wire("value", "twice");
    kgraph::Graph calls;
    calls.functions = { { "scaled", scaled } };
    calls.Add("three", "Add").Set("a", 1).Set("b", 2);
    calls.Add("call", "Function").Set("function", "scaled").Wire("x", "three");
    runtime.Set(calls);
    EXPECT_EQ(runtime.ValueOf("call", "result"), Value(6));
    const auto ports = runtime.PortsOf("call");
    const auto port = std::ranges::find(ports, "x", &kgraph::Port::name);
    ASSERT_NE(port, ports.end());
    EXPECT_EQ(port->type, "number");
}

// A function that cannot be read is said to be that, and not to be missing.
TEST_F(RobustTest, ACallSaysWhyItsFunctionCannotBeRead) {
    kgraph::Graph graph;
    graph.unreadFunctions["torn"] = "two nodes are called 'a'";
    graph.Add("call", "Function").Set("function", "torn");
    scene->runtime->Set(graph);
    EXPECT_EQ(scene->runtime->Status("call")->error, "its function 'torn' cannot be read: two nodes are called 'a'");
}

// A draw that can draw nothing of what it is given is a problem, and what it is of is said; one that waits is not.
TEST_F(RobustTest, ADrawThatRunsForNothingIsAProblem) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    runtime.Set(graph);
    Frame(); Frame();
    EXPECT_TRUE(runtime.Ok());
    EXPECT_TRUE(runtime.Check().empty()) << runtime.Check().front();
    // Its vertex shader reads what a mesh of these has not.
    graph.Add("shape", "Primitive");
    graph.Find("triangles")->Set("vertex.module", "skinned").Set("vertex.entry", "vertexMain").Set("fragment.module", "skinned").Set("fragment.entry", "fragmentMain");
    graph.Find("draw")->Wire("mesh", "shape");
    runtime.Set(graph);
    Frame(); Frame();
    EXPECT_FALSE(runtime.Ok());
    ASSERT_FALSE(runtime.Problems().empty());
}

// A loop whose turns all draw into one target: each clears it, and draws into it, before the next does.
TEST_F(RobustTest, EachTurnClearsAndDrawsBeforeTheNext) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    graph.Find("show")->pass = "shown";
    graph.passes = { "", "shown" };
    graph.Add("turns", "Repeat").Set("count", 3);
    graph.Add("wipe", "Draw").Wire("pipeline", "triangles").Wire("vertexCount", "turns", "count").Wire("firstInstance", "turns", "index");
    graph.Add("over", "Draw").Wire("pipeline", "triangles").Set("vertexCount", 3).Set("colorLoad", "eLoad").Wire("firstInstance", "turns", "index");
    std::erase_if(graph.nodes, [](const auto& node) { return node.id == "draw"; });
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    Frame(); Frame();
    const auto order = scene->Schedule();
    const auto at = [&](const std::string& id) { return std::ranges::find(order, id) - order.begin(); };
    for (int turn = 0; turn < 3; ++turn) {
        const std::string wipe = std::format("wipe [{}]", turn), over = std::format("over [{}]", turn);
        ASSERT_LT(at(over), static_cast<std::ptrdiff_t>(order.size()));
        EXPECT_LT(at(wipe), at(over)) << turn;
        if (turn > 0) EXPECT_LT(at(std::format("over [{}]", turn - 1)), at(wipe)) << "the one before is done with it";
    }
}

// Nothing in a list is nothing to do: what is wired from it rests, and starts when there is something.
TEST_F(RobustTest, WhatIsWiredFromAnEmptyListRests) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    graph.Add("some", "List");
    graph.Add("one", "Item").Wire("list", "some").Set("index", 0);
    graph.Add("twice", "Multiply").Wire("a", "one").Set("b", 2);
    graph.Add("layers", "Multiply").Wire("a", "some", "count").Set("b", 2);
    graph.Add("layered", "Image").Set("extent", Value::List { 4, 4 }).Wire("arrayLayers", "layers");
    graph.Add("its view", "ImageView").Wire("image", "layered");
    graph.Add("either", "Switch").Set("index", 1).Wire("option[0]", "one").Set("option[1]", 7);
    graph.Add("or else", "Item").Wire("list", "some").Set("index", 0).Set("otherwise", 5);
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_FALSE(runtime.Status("one")->note.empty()) << "and says so";
    EXPECT_EQ(runtime.ValueOf("either", "out"), Value(7)) << "what it chooses is there";
    EXPECT_EQ(runtime.ValueOf("or else", "out"), Value(5));
    Frame(); Frame();
    EXPECT_TRUE(runtime.Ok());
    EXPECT_TRUE(Green()) << "and the rest is drawn";
    graph.Find("some")->Set("item[0]", 4);
    runtime.Set(graph);
    EXPECT_EQ(runtime.ValueOf("twice", "out"), Value(8));
    EXPECT_EQ(runtime.ValueOf("or else", "out"), Value(4));
    EXPECT_EQ(runtime.ValueOf("layered", "arrayLayers"), Value(2));
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    Frame();
    // One past the end of a list with things in it is a mistake all the same.
    graph.Find("one")->Set("index", 3);
    runtime.Set(graph);
    EXPECT_FALSE(runtime.Status("one")->ok);
}

// While it is edited, a node that can no longer be built stands as it last worked, and what is wired from it runs on.
TEST_F(RobustTest, WhatWorkedStandsWhileItIsBroken) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    runtime.SetKeepsWorking(true);
    runtime.Set(graph);
    Frame(); Frame();
    ASSERT_TRUE(Green());
    graph.Find("triangles")->Set("fragment.module", "no such shader");
    runtime.Set(graph);
    for (int i = 0; i < 4; ++i) Frame();
    EXPECT_FALSE(runtime.Status("triangles")->ok);
    EXPECT_FALSE(runtime.Status("triangles")->note.empty());
    EXPECT_TRUE(runtime.Status("draw")->ok) << runtime.Status("draw")->error;
    EXPECT_TRUE(Green()) << "the picture is the one it was";
    EXPECT_EQ(runtime.Problems().size(), 1u) << "and one node says what is wrong";
    graph.Find("triangles")->Set("fragment.module", "triangle");
    runtime.Set(graph);
    EXPECT_TRUE(runtime.Ok());
    // As a game runs it: what fails is not drawn, and its followers are told from it.
    runtime.SetKeepsWorking(false);
    graph.Find("triangles")->Set("fragment.module", "no such shader");
    runtime.Set(graph);
    EXPECT_FALSE(runtime.Status("draw")->ok);
    EXPECT_TRUE(runtime.Status("draw")->follows);
    std::vector<std::string> roots;
    EXPECT_EQ(runtime.Following(&roots), 1u);
    ASSERT_EQ(roots.size(), 1u);
    EXPECT_TRUE(roots.front().starts_with("triangles")) << roots.front();
}

// A loop's turns share the pipeline they all make: many of them are as many draws, and one thing built.
TEST_F(RobustTest, AThousandTurnsShareOnePipeline) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    graph.Add("turns", "Repeat").Set("count", 1000);
    graph.Add("many", "GraphicsPipeline").Set("vertex.module", "triangle").Set("vertex.entry", "vertexMain")
        .Set("fragment.module", "triangle").Set("fragment.entry", "fragmentMain").Wire("framebuffer", "each target");
    graph.Add("each view", "ImageView").Wire("image", "canvas").Set("baseArrayLayer", 0).Wire("arrayLayerCount", "one of");
    graph.Add("one of", "Max").Set("a", 1).Wire("b", "none of");
    graph.Add("none of", "Multiply").Wire("a", "turns", "index").Set("b", 0);
    graph.Add("each target", "Framebuffer").Set("color[0].name", "color").Wire("color[0].view", "each view");
    graph.Add("draws", "Draw").Wire("pipeline", "many").Set("vertexCount", 3);
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.TurnsOf("draws").size(), 1000u);
    EXPECT_EQ(runtime.PipelinesMade(), 1u) << "with the one drawn outside the loop, which is alike";
    Frame();
    EXPECT_TRUE(runtime.Ok());
}

// What was found by the graphs at random, below: each said, and none of it a crash, a wait without end or a lost device.
TEST_F(RobustTest, LoopsWiredRoundAreSaidToBe) {
    kgraph::Graph graph;
    graph.Add("one", "Repeat").Wire("count", "two", "index");
    graph.Add("two", "Repeat").Wire("count", "one", "index");
    graph.Add("self", "Repeat").Wire("count", "self", "index");
    graph.Add("used", "Add").Wire("a", "one", "index").Set("b", 1);
    scene->runtime->Set(graph);
    EXPECT_FALSE(scene->runtime->Problems().empty());

    // Two in one another, of more turns than there is room for nodes.
    kgraph::Graph many;
    many.Add("outer", "Repeat").Set("count", 4000);
    many.Add("offset", "Multiply").Wire("a", "outer", "index").Set("b", 0);
    many.Add("inner", "Repeat").Wire("after", "offset").Set("count", 4000);
    many.Add("sum", "Add").Wire("a", "outer", "index").Wire("b", "inner", "index");
    scene->runtime->Set(many);
    EXPECT_FALSE(scene->runtime->Problems().empty());
}

TEST_F(RobustTest, MathsOfNoNumbersIsNone) {
    kgraph::Graph graph;
    graph.Add("none", "Multiply").Set("a", Value::List {}).Set("b", 2);
    scene->runtime->Set(graph);
    EXPECT_TRUE(scene->runtime->Status("none")->ok) << scene->runtime->Status("none")->error;
    EXPECT_EQ(scene->runtime->ValueOf("none", "out"), Value(Value::List {}));
}

TEST_F(RobustTest, ABlitPastItsImagesIsSaidOnTheNode) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    const auto why = [&](const char* input, const Value& value) {
        kgraph::Graph spoiled = graph;
        spoiled.Find("show")->Set(input, value);
        runtime.Set(spoiled);
        return runtime.Status("show")->ok ? std::string() : runtime.Status("show")->error;
    };
    EXPECT_NE(why("sourceExtent.x", 33), "");
    EXPECT_NE(why("sourceMip", 1), "");
    EXPECT_NE(why("sourceLayer", 1), "");
    EXPECT_NE(why("destinationExtent.x", 0), "");
    // One axis given, the others are what there is; and more than the window has room for is cut at its edge.
    EXPECT_EQ(why("destinationExtent.x", 16), "");
    Frame();
    EXPECT_EQ(why("destinationExtent.x", 4000), "");
    const auto logged = kor::log::LastSequence();
    Frame(); Frame();
    for (const auto& record : kor::log::HistorySince(logged)) if (record.level >= kor::log::Level::eError) ADD_FAILURE() << record.message;
    EXPECT_TRUE(Green());
    // Whole numbers are not a colour.
    graph.Add("ids", "Image").Set("format", "eR32_UINT").Set("extent", Value::List { 8, 8 }).Set("usage", Value::List { "eTransferSrc", "eStorage" });
    graph.Find("show")->Wire("source", "ids");
    runtime.Set(graph);
    EXPECT_FALSE(runtime.Status("show")->ok);
}

// An image wired where it cannot go is the image it was once it is wired back: what it was asked to be is forgotten.
TEST_F(RobustTest, AnImageForgetsWhatItCouldNotBe) {
    auto& runtime = *scene->runtime;
    for (const bool keeps : { false, true }) {
        runtime.SetKeepsWorking(keeps);
        const kgraph::Graph whole = Canvas();
        runtime.Set(whole);
        Frame();
        kgraph::Graph spoiled = whole;
        spoiled.Find("target")->Wire("depthStencil.view", "canvas view");
        runtime.Set(spoiled);
        Frame();
        EXPECT_FALSE(runtime.Ok());
        runtime.Set(whole);
        Frame(); Frame();
        EXPECT_TRUE(runtime.Ok()) << runtime.Problems().front();
        EXPECT_TRUE(Green());
    }
}

// What a check finds in a graph that runs: what nothing uses, and a loop nothing went round.
TEST_F(RobustTest, ACheckFindsWhatNothingUses) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph = Canvas();
    runtime.Set(graph);
    Frame(); Frame();
    EXPECT_TRUE(runtime.Check().empty());
    graph.Add("left", "Add").Set("a", 1).Set("b", 2);
    graph.Add("some", "List");
    graph.Add("turns", "Repeat").Wire("over", "some");
    graph.Add("of each", "Add").Wire("a", "turns", "index").Set("b", 1);
    runtime.Set(graph);
    Frame();
    EXPECT_TRUE(runtime.Ok());
    const auto found = runtime.Check();
    const auto says = [&](const std::string& what) { return std::ranges::any_of(found, [&](const std::string& each) { return each.find(what) != std::string::npos; }); };
    EXPECT_TRUE(says("left: nothing is wired from it"));
    EXPECT_TRUE(says("turns: it has no turns"));
    EXPECT_FALSE(says("draw:"));
}

// ---- at random ----------------------------------------------------------------------------------------------------

namespace {
    using Random = std::mt19937;
    /** How many times over the random tests go: KORAL_RANDOM_TESTS, to look harder than a run of every test does. */
    unsigned Times() { const char* asked = std::getenv("KORAL_RANDOM_TESTS"); return asked ? static_cast<unsigned>(std::max(std::atoi(asked), 1)) : 1u; }
    std::size_t Below(Random& random, const std::size_t count) { return std::uniform_int_distribution<std::size_t>(0, count - 1)(random); }

    /** Whether numbers below zero are among them: one taken for a count is four thousand million, which is not to be drawn. */
    bool belowZero = true;
    Value AnyValue(Random& random, const int depth = 0)
    {
        switch (Below(random, depth < 2 ? 10 : 7)) {
        case 0: return Value(0);
        case 1: return Value(1);
        case 2: return Value(belowZero ? -1 : 2);
        case 3: return Value(static_cast<double>(Below(random, 33)) * 0.5);
        case 4: return Value(Below(random, 2) == 0);
        case 5: return Value("eRGBA8_UNORM");
        case 6: return Value();
        case 7: return Value("no such thing");
        default: {
            Value::List list;
            for (std::size_t i = Below(random, 5); i > 0; --i) list.push_back(AnyValue(random, depth + 1));
            return Value(std::move(list));
        }
        }
    }

    /** Something done to a graph that nobody would do to it, or anybody might. */
    void Disturb(kgraph::Graph& graph, Random& random)
    {
        const auto& catalog = kgraph::Catalog();
        if (graph.nodes.empty()) { graph.Add("first", catalog[Below(random, catalog.size())].name); return; }
        auto& node = graph.nodes[Below(random, graph.nodes.size())];
        const auto& other = graph.nodes[Below(random, graph.nodes.size())];
        const auto* type = kgraph::FindType(node.type);
        const auto anyInput = [&]() -> std::string {
            if (type && !type->inputs.empty() && Below(random, 8) != 0) {
                std::string name = type->inputs[Below(random, type->inputs.size())].name;
                if (const auto list = name.find("[]"); list != std::string::npos) name.replace(list, 2, std::format("[{}]", Below(random, 3)));
                return name;
            }
            return "no such input";
        };
        switch (Below(random, 7)) {
        case 0: {
            const std::string id = std::format("n{}", random() % 100000);
            if (!graph.Find(id)) graph.Add(id, catalog[Below(random, catalog.size())].name);
            break;
        }
        case 1: { const std::string id = node.id; std::erase_if(graph.nodes, [&](const auto& each) { return each.id == id; }); break; }
        case 2: case 3: {
            const auto* from = kgraph::FindType(other.type);
            const std::string output = from && !from->outputs.empty() ? from->outputs[Below(random, from->outputs.size())].name : "out";
            const std::string source = other.id;
            node.Wire(anyInput(), source, output);
            break;
        }
        case 4: if (!node.inputs.empty()) { auto at = node.inputs.begin(); std::advance(at, static_cast<std::ptrdiff_t>(Below(random, node.inputs.size()))); node.inputs.erase(at); } break;
        default: node.Set(anyInput(), AnyValue(random)); break;
        }
    }

    void ExpectReadBackTheSame(const kgraph::Graph& graph)
    {
        kgraph::Graph read;
        std::string error;
        const std::string written = graph.ToJson();
        ASSERT_TRUE(kgraph::Graph::FromJson(written, read, error)) << error << "\n" << written;
        EXPECT_EQ(read.ToJson(), written);
        EXPECT_EQ(read.nodes, graph.nodes);
    }
}

// Graphs of any nodes, wired anyhow: each is read back from what it is written as, and said what is wrong with.
TEST_F(RobustTest, GraphsMadeAtRandomAreToldWhatIsWrongWithThem) {
    for (unsigned seed = 0; seed < 60 * Times(); ++seed) {
        SCOPED_TRACE(std::format("seed {}", seed));
        Random random(seed);
        kgraph::Graph graph;
        scene->runtime->SetKeepsWorking(seed % 2 == 1);
        for (int step = 0; step < 60; ++step) {
            Disturb(graph, random);
            // (Built, and no frame drawn of it: a number made up here is not to be how long a shader goes round.)
            if (step % 4 == 0) { ExpectReadBackTheSame(graph); scene->runtime->Set(graph); (void)scene->runtime->Problems(); (void)scene->runtime->Check(); }
        }
        if (HasFatalFailure()) return;
    }
    scene->runtime->Set({});
    Frame();
}

// And the engine's own functions, each called and then spoiled a little at a time.
TEST_F(RobustTest, TheEnginesFunctionsSpoiledAreStillGraphs) {
    const auto functions = EveryFunction();
    unsigned seed = 0;
    for (unsigned time = 0; time < Times(); ++time) for (const auto& [name, function] : functions) {
        SCOPED_TRACE(std::format("{}, seed {}", name, seed + 1));
        ExpectReadBackTheSame(*function);
        Random random(++seed);
        auto spoiled = std::make_shared<kgraph::Graph>(*function);
        scene->runtime->SetKeepsWorking(seed % 2 == 1);
        for (int step = 0; step < 4; ++step) {
            kgraph::Graph graph;
            graph.functions = functions;
            graph.functions[name] = spoiled;
            graph.Add("call", "Function").Set("function", name);
            scene->runtime->Set(graph);
            (void)scene->runtime->Problems();
            (void)scene->runtime->Check();
            spoiled = std::make_shared<kgraph::Graph>(*spoiled);
            for (int i = 0; i < 2; ++i) Disturb(*spoiled, random);
        }
    }
    scene->runtime->Set({});
    Frame();
}

// A graph that draws, spoiled and drawn as it is, mended and drawn as it was.
TEST_F(RobustTest, ASpoiledPictureIsMended) {
    auto& runtime = *scene->runtime;
    const kgraph::Graph whole = Canvas();
    belowZero = false;
    for (unsigned seed = 0; seed < 80 * Times(); ++seed) {
        SCOPED_TRACE(std::format("seed {}", seed));
        Random random(1000 + seed);
        runtime.SetKeepsWorking(seed % 2 == 1);
        kgraph::Graph graph = whole;
        for (std::size_t i = 1 + Below(random, 4); i > 0; --i) Disturb(graph, random);
        runtime.Set(graph);
        const auto logged = kor::log::LastSequence();
        Frame();
        // What Vulkan's validation says (a debug build's) is what a node let through: it may be the device that is lost next.
        for (const auto& record : kor::log::HistorySince(logged))
            if (record.level >= kor::log::Level::eError) ADD_FAILURE() << record.message << "\n" << graph.ToJson();
        if (HasFailure()) break;
        runtime.Set(whole);
        Frame(); Frame();
        ASSERT_TRUE(runtime.Ok()) << runtime.Problems().front();
        ASSERT_TRUE(Green());
    }
    belowZero = true;
}
