// What is done more than once, one of several ways, or not at all — a Repeat's loop written out a turn a node, a
// Previous and an Element of it, a Switch, a pass left out — and what a node made, copied out to be looked at.
// Offscreen, with no windowing system.

#include <gtest/gtest.h>
#include <fstream>
#include <filesystem>

#include <algorithm>
#include <array>
#include <cstring>

#include <capiInterop.h>
#include <image.h>

#include <kgraph/scene.h>

#include "support.h"

namespace {
    using support::Frame;
    using support::GraphScene;
    using kgraph::Value;

    class FlowTest : public ::testing::Test {
    protected:
        void SetUp() override {
            if (!support::App()) GTEST_SKIP() << "no Vulkan device: " << support::Reason();
            GraphScene::withWorld = true;
            scene = support::App()->OpenOffscreen<GraphScene>({ .title = "flow", .extent = { support::Size, support::Size } });
            ASSERT_NE(scene, nullptr);
        }
        void TearDown() override {
            if (scene) { support::App()->Close(*scene); Frame(); }
        }
        GraphScene* scene = nullptr;
    };
}

// A call wired from another call takes what that one gives, whichever is written out first; and a call in a loop is
// there once a turn, an Element of it what one of its outputs was on that turn.
TEST_F(FlowTest, CallsAreWiredToOneAnotherAndAnElementTakesATurnOfOne) {
    auto& runtime = *scene->runtime;
    // Times three, plus one: and twice that, wired from it.
    auto tripled = std::make_shared<kgraph::Graph>();
    tripled->Add("x", "FunctionInput").Set("name", "x").Set("kind", "eValue");
    tripled->Add("times", "Multiply").Wire("a", "x").Set("b", 3);
    tripled->Add("plus", "Add").Wire("a", "times").Set("b", 1);
    tripled->Add("result", "FunctionOutput").Set("name", "result").Wire("value", "plus");
    tripled->Add("same", "FunctionOutput").Set("name", "same").Wire("value", "x");
    tripled->Find("same")->y = 100;
    kgraph::Graph graph;
    graph.functions = { { "tripled", tripled } };
    graph.Add("turns", "Repeat").Set("count", 3);
    // The one wired from the other is first in the graph: written out before what it is given comes from.
    graph.Add("after", "Function").Set("function", "tripled").Wire("x", "before", "result");
    graph.Add("before", "Function").Set("function", "tripled").Wire("x", "turns", "index");
    graph.Add("last", "Element").Set("of", "after");
    graph.Add("first", "Element").Set("of", "after").Set("index", 0);
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    ASSERT_TRUE(runtime.Ok());
    EXPECT_EQ(runtime.ValueOf("first"), Value(4)) << "(0 * 3 + 1) * 3 + 1";
    EXPECT_EQ(runtime.ValueOf("last"), Value(22)) << "(2 * 3 + 1) * 3 + 1";

    graph.Add("given", "Element").Set("of", "before").Set("index", 2).Set("output", "same");
    runtime.Set(graph);
    EXPECT_FALSE(runtime.Status("given")->ok) << "'same' is x itself, which no node of the loop makes: it says so";
    EXPECT_NE(runtime.Status("given")->error.find("take the Element of a node of the loop"), std::string::npos) << runtime.Status("given")->error;

    graph.Find("given")->Set("output", "nothing");
    runtime.Set(graph);
    EXPECT_NE(runtime.Status("given")->error.find("no output 'nothing'"), std::string::npos) << runtime.Status("given")->error;
    graph.Find("after")->Wire("x", "before", "missing");
    runtime.Set(graph);
    EXPECT_FALSE(runtime.Ok()) << "given an output its function has not";
}

// A Reference to a call, as the editor makes one to use a node of another page there: what is wired from it is wired
// from what the call's outputs are, as a wire straight from the call would be — through a Reference of a Reference too.
TEST_F(FlowTest, AReferenceToACallGivesWhatTheCallGives) {
    auto& runtime = *scene->runtime;
    auto tripled = std::make_shared<kgraph::Graph>();
    tripled->Add("x", "FunctionInput").Set("name", "x").Set("kind", "eValue");
    tripled->Add("times", "Multiply").Wire("a", "x").Set("b", 3);
    tripled->Add("result", "FunctionOutput").Set("name", "result").Wire("value", "times");
    kgraph::Graph graph;
    graph.functions = { { "tripled", tripled } };
    graph.Add("call", "Function").Set("function", "tripled").Set("x", 5);
    graph.Add("call (in b)", "Reference").Set("node", "call");
    graph.Add("call (in c)", "Reference").Set("node", "call (in b)");
    graph.Add("plus", "Add").Wire("a", "call (in b)", "result").Set("b", 1);
    graph.Add("again", "Add").Wire("a", "call (in c)", "result").Set("b", 2);
    // A call given what a Reference to another call gives: written out with it, in the same round.
    graph.Add("given", "Function").Set("function", "tripled").Wire("x", "call (in b)", "result");
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    ASSERT_TRUE(runtime.Ok());
    EXPECT_EQ(runtime.ValueOf("plus"), Value(16));
    EXPECT_EQ(runtime.ValueOf("again"), Value(17));
    EXPECT_EQ(runtime.ValueOf("given", "result"), Value(45));
    // The Reference itself, as the editor shows it: what the call gives, and how it fares.
    EXPECT_EQ(runtime.ValueOf("call (in b)", "result"), Value(15));
    EXPECT_EQ(runtime.ValueOf("call (in c)", "result"), Value(15));
    ASSERT_NE(runtime.Status("call (in c)"), nullptr);
    EXPECT_TRUE(runtime.Status("call (in c)")->ok);
    ASSERT_EQ(runtime.OutputsOf("call (in b)").size(), 1u);
    EXPECT_EQ(runtime.OutputsOf("call (in b)")[0].name, "result");
}

// A loop in a function: its Previous and its Elements name its nodes, and name them as the call has them written out.
TEST_F(FlowTest, ALoopInAFunctionNamesItsOwnNodes) {
    auto& runtime = *scene->runtime;
    auto summed = std::make_shared<kgraph::Graph>();
    summed->Add("start", "FunctionInput").Set("name", "start").Set("kind", "eValue");
    summed->Add("turns", "Repeat").Set("count", 3);
    summed->Add("first", "Add").Wire("a", "start").Set("b", 0);
    summed->Add("tens", "Multiply").Wire("a", "turns", "index").Set("b", 10);
    summed->Add("before", "Previous").Set("of", "sum").Set("first", "first");
    summed->Add("sum", "Add").Wire("a", "tens").Wire("b", "before");
    summed->Add("last", "Element").Set("of", "sum");
    summed->Add("total", "FunctionOutput").Set("name", "total").Wire("value", "last");
    kgraph::Graph graph;
    graph.functions = { { "summed", summed } };
    graph.Add("call", "Function").Set("function", "summed").Set("start", 5);
    graph.Add("again", "Function").Set("function", "summed").Set("start", 1);
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    ASSERT_TRUE(runtime.Ok());
    EXPECT_EQ(runtime.ValueOf("call", "total"), Value(35)) << "5, then 10 more, then 20 more: each turn the one before";
    EXPECT_EQ(runtime.ValueOf("again", "total"), Value(31)) << "each call its own loop";
}

// A node wired from a Repeat is there once a turn, each with the turn's number where it took the Repeat's. A
// Previous is what a node made the turn before, and an Element what it made on one turn.
TEST_F(FlowTest, ALoopIsWrittenOutATurnANode) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("turns", "Repeat").Set("count", 3);
    graph.Add("start", "Double").Set("value", 5);
    graph.Add("tens", "Multiply").Wire("a", "turns", "index").Set("b", 10);
    graph.Add("before", "Previous").Set("of", "tens").Set("first", "start");
    graph.Add("sum", "Add").Wire("a", "tens").Wire("b", "before");
    graph.Add("down", "Subtract").Wire("a", "turns", "reverse").Wire("b", "turns", "count");
    graph.Add("last", "Element").Set("of", "sum");
    graph.Add("second", "Element").Set("of", "sum").Set("index", 1);
    graph.Add("either", "Switch").Set("index", 1).Wire("option[0]", "start").Wire("option[1]", "last");
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    ASSERT_TRUE(runtime.Ok());

    EXPECT_EQ(runtime.TurnsOf("sum"), (std::vector<std::string> { "sum [0]", "sum [1]", "sum [2]" }));
    EXPECT_TRUE(runtime.TurnsOf("start").empty()) << "what is wired from no Repeat is in no loop";
    EXPECT_TRUE(runtime.TurnsOf("last").empty()) << "an Element is how a loop is left";
    EXPECT_EQ(runtime.ValueOf("sum [0]"), Value(5)) << "nothing on the first turn, and what 'first' names before it";
    EXPECT_EQ(runtime.ValueOf("sum [1]"), Value(10)) << "ten, and the nothing of the turn before";
    EXPECT_EQ(runtime.ValueOf("sum [2]"), Value(30));
    EXPECT_EQ(runtime.ValueOf("down [0]"), Value(-1)) << "counted from the last, less how many there are";
    EXPECT_EQ(runtime.ValueOf("last"), Value(30));
    EXPECT_EQ(runtime.ValueOf("second"), Value(10));
    EXPECT_EQ(runtime.ValueOf("either"), Value(30)) << "the option its index says";
    EXPECT_EQ(runtime.ValueOf("sum"), Value(5)) << "asked about by its own id, a node of a loop answers for its first turn";
    ASSERT_NE(runtime.Status("sum"), nullptr);
    EXPECT_TRUE(runtime.Status("sum")->ok);
    EXPECT_EQ(runtime.Current(), graph) << "the graph is kept as it was written: the loop is a loop";

    // What cannot be written out is said on the node.
    graph.Find("either")->Set("index", 4);
    runtime.Set(graph);
    EXPECT_NE(runtime.Status("either")->error.find("no 'option[4]'"), std::string::npos) << runtime.Status("either")->error;
    graph.Find("before")->inputs.erase("first");
    graph.Find("second")->Set("index", 7);
    runtime.Set(graph);
    EXPECT_NE(runtime.Status("before")->error.find("'first'"), std::string::npos) << runtime.Status("before")->error;
    EXPECT_NE(runtime.Status("second")->error.find("there is no turn 7"), std::string::npos) << runtime.Status("second")->error;
    EXPECT_FALSE(runtime.Ok());
}

// A loop's count wired: from what gives a number, which the loop is not of. As many turns as it gives once the graph
// has run — one until then — and written out again with as many when it gives another.
TEST_F(FlowTest, ALoopsCountIsWhatItIsWiredFrom) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("n", "Double").Set("value", 4);
    graph.Add("turns", "Repeat").Wire("count", "n");
    graph.Add("tens", "Multiply").Wire("a", "turns", "index").Set("b", 10);
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    for (int i = 0; i < 3; ++i) Frame();
    ASSERT_TRUE(runtime.Ok());
    EXPECT_EQ(runtime.TurnsOf("tens").size(), 4u) << "as many as it is wired from";
    EXPECT_EQ(runtime.ValueOf("tens [3]"), Value(30));

    graph.Find("n")->Set("value", 2);
    runtime.Set(graph);
    for (int i = 0; i < 3; ++i) Frame();
    EXPECT_EQ(runtime.TurnsOf("tens").size(), 2u) << "and as many again, when it gives another";
    EXPECT_EQ(runtime.ValueOf("tens [1]"), Value(10));
    EXPECT_EQ(runtime.Current(), graph) << "the graph is kept as it was written";
}

// A loop in a loop: a Repeat wired from one — here how many turns it has, one more on each turn of the outer — is in
// it, written out a loop a turn. What is wired from both is in the inner, a node for each turn of each; a Previous is
// the inner's turn before, and an Element of one takes the outer's last turn and the inner's its index says.
TEST_F(FlowTest, ALoopInALoopIsWrittenOutATurnOfEach) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("rows", "Repeat").Set("count", 3);
    graph.Add("more", "Add").Wire("a", "rows", "index").Set("b", 1);
    graph.Add("columns", "Repeat").Wire("count", "more");
    graph.Add("tens", "Multiply").Wire("a", "rows", "index").Set("b", 10);
    graph.Add("cell", "Add").Wire("a", "tens").Wire("b", "columns", "index");
    graph.Add("zero", "Double").Set("value", 0);
    graph.Add("before", "Previous").Set("of", "sum").Set("first", "zero");
    graph.Add("sum", "Add").Wire("a", "cell").Wire("b", "before");
    graph.Add("last", "Element").Set("of", "cell");
    graph.Add("first of the last", "Element").Set("of", "cell").Set("index", 0);
    graph.Add("total", "Element").Set("of", "sum");
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    for (int i = 0; i < 4; ++i) Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    ASSERT_TRUE(runtime.Ok());

    EXPECT_EQ(runtime.TurnsOf("cell"), (std::vector<std::string> { "cell [0] [0]", "cell [1] [0]", "cell [1] [1]", "cell [2] [0]", "cell [2] [1]", "cell [2] [2]" }))
        << "one, two, three turns of the inner on each of the outer";
    EXPECT_EQ(runtime.ValueOf("cell [2] [1]"), Value(21)) << "the outer's ten times, and the inner's";
    EXPECT_EQ(runtime.ValueOf("cell [1] [0]"), Value(10));
    EXPECT_EQ(runtime.ValueOf("sum [2] [2]"), Value(63)) << "the inner's turn before: 20, 41, 63";
    EXPECT_EQ(runtime.ValueOf("last"), Value(22)) << "the outer's last turn, the inner's last";
    EXPECT_EQ(runtime.ValueOf("first of the last"), Value(20)) << "the outer's last, the inner's first";
    EXPECT_EQ(runtime.ValueOf("total"), Value(63));

    // Two loops neither in the other: no node is in both.
    graph.Add("other", "Repeat").Set("count", 2);
    graph.Find("cell")->Wire("b", "other", "index");
    graph.Find("tens")->Wire("a", "rows", "index");
    runtime.Set(graph);
    ASSERT_NE(runtime.Status("cell"), nullptr);
    EXPECT_NE(runtime.Status("cell")->error.find("neither in the other"), std::string::npos) << runtime.Status("cell")->error;
}

// A Bundle is a value too, as the graph runs: its members by name. So what takes one value takes it — a Switch picks one
// of two, and an Unbundle takes that apart then — and what works out numbers works out a struct, member by member.
TEST_F(FlowTest, AStructIsAValueThatGoesWhereAValueGoes) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("near", "Bundle").Set("names", Value::List { "distance", "tint" }).Set("field.distance", 1).Set("field.tint", Value::List { 1, 0, 0 });
    graph.Add("far", "Bundle").Set("names", Value::List { "distance", "tint" }).Set("field.distance", 10).Set("field.tint", Value::List { 0, 0, 1 });
    graph.Add("which", "Switch").Set("index", 1).Wire("option[0]", "near").Wire("option[1]", "far");
    graph.Add("parts", "Unbundle").Wire("of", "which");
    graph.Add("further", "Add").Wire("a", "parts", "distance").Set("b", 1);
    graph.Add("both", "Add").Wire("a", "near").Wire("b", "far");
    graph.Add("twice", "Multiply").Wire("a", "near").Set("b", 2);
    graph.Add("halfway", "Lerp").Wire("a", "near").Wire("b", "far").Set("t", 0.5);
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    ASSERT_TRUE(runtime.Ok());

    const Value farValue(Value::Members { { "distance", Value(10) }, { "tint", Value(Value::List { 0, 0, 1 }) } });
    EXPECT_EQ(runtime.ValueOf("which"), farValue) << "the one its index says, whole";
    EXPECT_EQ(runtime.ValueOf("parts", "distance"), Value(10)) << "taken apart as the graph runs";
    EXPECT_EQ(runtime.ValueOf("further"), Value(11));
    EXPECT_EQ(runtime.ValueOf("both"), Value(Value::Members { { "distance", Value(11) }, { "tint", Value(Value::List { 1, 0, 1 }) } })) << "member by member";
    EXPECT_EQ(runtime.ValueOf("twice"), Value(Value::Members { { "distance", Value(2) }, { "tint", Value(Value::List { 2, 0, 0 }) } })) << "a number with every member";
    EXPECT_EQ(runtime.ValueOf("halfway"), Value(Value::Members { { "distance", Value(5.5) }, { "tint", Value(Value::List { 0.5, 0, 0.5 }) } }));
    const auto outputs = runtime.OutputsOf("parts");
    EXPECT_NE(std::ranges::find(outputs, "tint", &kgraph::Port::name), outputs.end()) << "an output for each member it took apart";

    // Two structs of different members do not go together.
    graph.Find("far")->Set("names", Value::List { "distance" }).inputs.erase("field.tint");
    runtime.Set(graph);
    ASSERT_NE(runtime.Status("both"), nullptr);
    EXPECT_NE(runtime.Status("both")->error.find("'tint'"), std::string::npos) << runtime.Status("both")->error;
}

// Any level and layer of an image is copied out, and the rest of it is said: how many levels and layers, its usage, how big.
TEST_F(FlowTest, AnyLevelAndLayerOfAnImageIsLookedAt) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("picture", "Image").Set("format", "eRGBA8_UNORM").Set("extent.x", 8).Set("extent.y", 4).Set("mipLevels", 3).Set("arrayLayers", 2)
        .Set("usage", Value::List { "eTransferDst", "eTransferSrc", "eSampled" });
    graph.Add("paint", "Clear").Wire("image", "picture").Set("color", Value::List { 1, 0.5, 0, 1 });
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    runtime.Watch("picture", 2, 1);
    for (int i = 0; i < 4; ++i) Frame();
    EXPECT_EQ(runtime.WatchProblem("picture"), "");
    auto peek = runtime.Watched("picture");
    ASSERT_TRUE(peek);
    EXPECT_EQ(peek->extent, kor::UVec3(2, 1, 1)) << "its third level";
    EXPECT_EQ(peek->fullExtent, kor::UVec3(8, 4, 1));
    EXPECT_EQ(peek->mips, 3u);
    EXPECT_EQ(peek->layers, 2u);
    EXPECT_EQ(peek->mip, 2u);
    EXPECT_EQ(peek->layer, 1u);
    EXPECT_EQ(peek->type, "2D");
    EXPECT_EQ(peek->samples, 1u);
    EXPECT_NE(std::ranges::find(peek->usage, "eTransferSrc"), peek->usage.end());
    EXPECT_EQ(peek->byteSize, (8u * 4u + 4u * 2u + 2u * 1u) * 4u * 2u) << "every level of both layers";
    EXPECT_EQ(peek->bytes.size(), 2u * 1u * 4u);

    // A level it has not is its last; and asked for another, the copy is of that from a frame or two on.
    runtime.Watch("picture", 9, 0);
    for (int i = 0; i < 4; ++i) Frame();
    peek = runtime.Watched("picture");
    ASSERT_TRUE(peek);
    EXPECT_EQ(peek->mip, 2u);
    EXPECT_EQ(peek->layer, 0u);
    runtime.Watch("picture", 0, 0);
    for (int i = 0; i < 4; ++i) Frame();
    peek = runtime.Watched("picture");
    ASSERT_TRUE(peek);
    EXPECT_EQ(peek->extent, kor::UVec3(8, 4, 1));
    ASSERT_EQ(peek->bytes.size(), 8u * 4u * 4u);
    EXPECT_EQ(peek->bytes[0], std::byte { 255 }) << "what the Clear cleared: the first level of the first layer";
}

// A picture of a file's that no node is is copied out all the same, by the name it is found by: every level of it,
// each as its levels were made — the texels of the level asked for, not the first level's size of them.
TEST_F(FlowTest, AFilesPictureIsLookedAtByItsName) {
    auto& runtime = *scene->runtime;
    // 8 by 8 texels of a TGA: its left half red and its right half blue (as the file has them: blue, green, red, alpha).
    const auto file = std::filesystem::temp_directory_path() / "kgraph-peek.tga";
    {
        std::ofstream out(file, std::ios::binary);
        const unsigned char header[18] { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0, 8, 0, 32, 8 };
        out.write(reinterpret_cast<const char*>(header), sizeof(header));
        const unsigned char red[4] { 0, 0, 255, 255 }, blue[4] { 255, 0, 0, 255 };
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) out.write(reinterpret_cast<const char*>(x < 4 ? red : blue), 4);
    }
    const std::string id = "@" + file.generic_string();
    runtime.Set(kgraph::Graph {});
    const auto level = [&](const std::uint32_t mip) {
        runtime.Watch(id, mip, 0);
        std::optional<kgraph::Peek> peek;
        for (int i = 0; i < 200; ++i) {
            Frame();
            if ((peek = runtime.Watched(id)) && peek->mip == mip) break;
        }
        return peek;
    };
    const auto texel = [](const kgraph::Peek& peek, const std::uint32_t x) {
        return std::array { static_cast<int>(peek.bytes[x * 4]), static_cast<int>(peek.bytes[x * 4 + 1]), static_cast<int>(peek.bytes[x * 4 + 2]) };
    };
    using RGB = std::array<int, 3>;
    auto peek = level(0);
    ASSERT_TRUE(peek) << runtime.WatchProblem(id);
    EXPECT_EQ(peek->fullExtent, kor::UVec3(8, 8, 1));
    EXPECT_EQ(peek->mips, 4u) << "its levels are made when it is read";
    EXPECT_TRUE(runtime.Ok()) << "nothing of it is in the graph";
    ASSERT_EQ(peek->bytes.size(), 8u * 8u * 4u);
    EXPECT_EQ(texel(*peek, 0), (RGB { 255, 0, 0 }));
    EXPECT_EQ(texel(*peek, 7), (RGB { 0, 0, 255 }));

    peek = level(1);
    ASSERT_TRUE(peek);
    EXPECT_EQ(peek->extent, kor::UVec3(4, 4, 1));
    ASSERT_EQ(peek->bytes.size(), 4u * 4u * 4u);
    EXPECT_EQ(texel(*peek, 1), (RGB { 255, 0, 0 })) << "the second level holds its own texels";
    EXPECT_EQ(texel(*peek, 2), (RGB { 0, 0, 255 }));

    peek = level(3);
    ASSERT_TRUE(peek);
    EXPECT_EQ(peek->extent, kor::UVec3(1, 1, 1));
    ASSERT_EQ(peek->bytes.size(), 4u);
    EXPECT_NEAR(texel(*peek, 0)[0], 127, 2) << "the last is the whole of it: half red, half blue";
    EXPECT_NEAR(texel(*peek, 0)[2], 127, 2);
    runtime.Unwatch(id);
    std::filesystem::remove(file);
}

// A pass can be left out; and what a node made is copied out to be looked at: an image's texels, a buffer's bytes.
TEST_F(FlowTest, APassIsLeftOutAndWhatANodeMadeIsLookedAt) {
    auto& runtime = *scene->runtime;
    support::Give(scene->world, scene->world.Create(), "PointLight", { { "color", { 0.25f, 0.5f, 1.f } }, { "intensity", { 2.f } }, { "range", { 7.f } } });
    kgraph::Graph graph;
    graph.Add("picture", "Image").Set("format", "eRGBA8_UNORM").Set("extent.x", 8).Set("extent.y", 4)
        .Set("usage", Value::List { "eTransferDst", "eTransferSrc", "eSampled" });
    graph.Add("paint", "Clear").Wire("image", "picture").Set("color", Value::List { 1, 0.5, 0, 1 });
    graph.Add("lamps", "ForEach").Set("component", "PointLight");
    graph.Add("lights", "ShaderBuffer").Set("module", "lights").Set("entry", "computeMain").Set("parameter", "lights")
        .Wire("field.color", "lamps", "field.color").Wire("field.range", "lamps", "field.range");
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;

    EXPECT_FALSE(runtime.Watched("picture")) << "nothing is copied out that nobody asked to see";
    runtime.Watch("picture");
    runtime.Watch("lights");
    for (int i = 0; i < 4; ++i) Frame();
    EXPECT_EQ(runtime.WatchProblem("picture"), "");
    const auto picture = runtime.Watched("picture");
    ASSERT_TRUE(picture);
    EXPECT_TRUE(picture->image);
    EXPECT_EQ(picture->format, "eRGBA8_UNORM");
    EXPECT_EQ(picture->extent, kor::UVec3(8, 4, 1));
    ASSERT_EQ(picture->bytes.size(), 8u * 4u * 4u);
    EXPECT_EQ(picture->bytes[0], std::byte { 255 });
    EXPECT_NEAR(static_cast<int>(picture->bytes[1]), 128, 1);
    EXPECT_EQ(picture->bytes[2], std::byte { 0 });
    const auto texel = kgraph::TexelLayoutOf(picture->format);
    EXPECT_EQ(texel.channels, 4);
    EXPECT_EQ(texel.bits, 8);
    EXPECT_EQ(kgraph::TexelLayoutOf("eD32_SFLOAT").kind, 'f');
    EXPECT_TRUE(kgraph::TexelLayoutOf("eD32_SFLOAT").depth);

    // A buffer a shader lays out says what its bytes are: each field, and where in an element it is.
    const auto lights = runtime.Watched("lights");
    ASSERT_TRUE(lights);
    EXPECT_FALSE(lights->image);
    EXPECT_EQ(lights->stride, 48u);
    EXPECT_EQ(lights->count, 1u);
    const auto color = std::ranges::find(lights->fields, "color", &kgraph::Peek::Field::name);
    ASSERT_NE(color, lights->fields.end());
    EXPECT_EQ(color->numbers, 4u);
    float blue = 0.f;
    ASSERT_GE(lights->bytes.size(), color->offset + 12u);
    std::memcpy(&blue, lights->bytes.data() + color->offset + 8, 4);
    EXPECT_EQ(blue, 1.f);
    EXPECT_TRUE(runtime.Ok()) << "watching adds nothing to the graph that is saved";
    EXPECT_EQ(runtime.Current(), graph);

    // Left out, the pass does not run; the node is still there, and still ok.
    const auto runs = [&](const char* pass) { const auto order = scene->Schedule(); return std::ranges::find(order, pass) != order.end(); };
    EXPECT_TRUE(runs("paint"));
    runtime.Unwatch("lights");
    graph.Find("paint")->Set("enabled", false);
    runtime.Set(graph);
    Frame();
    Frame();
    EXPECT_FALSE(runs("paint"));
    EXPECT_TRUE(runtime.Status("paint")->ok);
    EXPECT_FALSE(runtime.Watched("lights"));
    EXPECT_TRUE(runtime.Watched("picture")) << "what is still watched is still copied out, whatever the graph is set to";
}

// What a DebugView shows, a scene view samples: its picture is made to be sampled, though nothing in the graph samples it —
// a picture a compute pass alone writes, given no usage, would otherwise be made only to be written.
TEST_F(FlowTest, ADebugViewsPictureIsMadeToBeSampled) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("heat", "Image").Set("format", "eRGBA8_UNORM").Set("extent.x", 8).Set("extent.y", 8);
    graph.Add("heat view", "DebugView").Set("name", "Heat").Wire("picture", "heat");
    graph.Add("warm", "ComputePass").Set("module", "fill").Set("entry", "computeMain").Wire("param.target", "heat")
        .Set("cover", "target").Wire("enabled", "heat view", "shown");
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    runtime.ShowDebugView("heat view");
    runtime.SetEditorView(true);
    for (int i = 0; i < 4; ++i) Frame();
    EXPECT_TRUE(runtime.Status("warm")->ok);
    const auto shown = runtime.ResourceOf("heat view");
    ASSERT_TRUE(shown && shown->handle);
    const auto usage = kor::capi::ImageOf(shown->handle)->UsageFlags();
    EXPECT_FALSE(!(usage & kor::Image::Usage::eSampled)) << "a scene view samples what it shows";
    EXPECT_FALSE(!(usage & kor::Image::Usage::eStorage)) << "and the pass still writes it";
}

// A DebugView is a picture an editor's scene view can show in place of the graph's: listed by its name, its passes run
// only while it is shown, and only in the runtime that shows it. A pass is for every view, the game's or the editor's;
// and a pipeline whose shader declares `koralDebugView` is built with the channel the view asks for.
TEST_F(FlowTest, ADebugViewIsShownInTheViewThatAsksForIt) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    const auto image = [&](const char* id) {
        graph.Add(id, "Image").Set("format", "eRGBA8_UNORM").Set("extent.x", 8).Set("extent.y", 8)
            .Set("usage", Value::List { "eTransferDst", "eTransferSrc", "eSampled", "eStorage" });
    };
    image("picture");
    image("heat");
    image("editor only");
    image("game only");
    image("channel");
    graph.Add("paint", "Clear").Wire("image", "picture").Set("color", Value::List { 1, 0, 0, 1 });
    graph.Add("heat view", "DebugView").Set("name", "Heat").Wire("picture", "heat");
    graph.Add("warm", "Clear").Wire("image", "heat").Set("color", Value::List { 0, 1, 0, 1 }).Wire("enabled", "heat view", "shown");
    graph.Add("for the editor", "Clear").Wire("image", "editor only").Set("views", "editor");
    graph.Add("for the game", "Clear").Wire("image", "game only").Set("views", "game");
    graph.Add("channel pipeline", "ComputePipeline").Set("compute.module", "debugChannel").Set("compute.entry", "computeMain").Wire("param.target", "channel");
    graph.Add("show channel", "Dispatch").Wire("pipeline", "channel pipeline").Set("groups", Value::List { 1, 1, 1 });
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;

    const auto runs = [&](const char* pass) { const auto order = scene->Schedule(); return std::ranges::find(order, pass) != order.end(); };
    const auto views = runtime.DebugViews();
    ASSERT_EQ(views.size(), 1u);
    EXPECT_EQ(views.front().id, "heat view");
    EXPECT_EQ(views.front().name, "Heat");
    Frame();
    Frame();
    EXPECT_TRUE(runs("paint"));
    EXPECT_FALSE(runs("warm")) << "nothing makes a debug view's picture while it is not shown";
    EXPECT_TRUE(runs("for the game")) << "a runtime is the game's view unless it is told otherwise";
    EXPECT_FALSE(runs("for the editor"));

    runtime.ShowDebugView("heat view");
    runtime.SetEditorView(true);
    runtime.Watch("channel");
    for (int i = 0; i < 4; ++i) Frame();
    EXPECT_EQ(runtime.ShownDebugView(), "heat view");
    EXPECT_TRUE(runs("warm"));
    EXPECT_EQ(runtime.ResourceOf("heat view"), runtime.ResourceOf("heat")) << "what it shows is its picture";
    EXPECT_FALSE(runs("for the game"));
    EXPECT_TRUE(runs("for the editor"));
    EXPECT_EQ(runtime.Current(), graph) << "what is shown is the view's, not the graph's";
    auto channel = runtime.Watched("channel");
    ASSERT_TRUE(channel);
    EXPECT_EQ(channel->bytes[1], std::byte { 0 }) << "the lit colour, as without it";

    runtime.SetShaderDebugView(static_cast<int>(kgraph::ShaderDebugChannel::eEmissive));
    for (int i = 0; i < 4; ++i) Frame();
    channel = runtime.Watched("channel");
    ASSERT_TRUE(channel);
    EXPECT_NEAR(static_cast<int>(channel->bytes[1]), 128, 1) << "built again with the channel asked for";

    // Given on the node, the graph's own says.
    graph.Find("channel pipeline")->Set("constant.koralDebugView", 2);
    runtime.Set(graph);
    for (int i = 0; i < 4; ++i) Frame();
    channel = runtime.Watched("channel");
    ASSERT_TRUE(channel);
    EXPECT_NEAR(static_cast<int>(channel->bytes[1]), 51, 1);

    runtime.ShowDebugView({});
    runtime.SetEditorView(false);
    for (int i = 0; i < 3; ++i) Frame();
    EXPECT_FALSE(runs("warm"));
    EXPECT_TRUE(runs("for the game"));
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
}

// Lists hold anything, and are taken apart and put together: in groups, one by number, lists of lists as one, and gone
// through a value at a time, however many.
TEST_F(FlowTest, AListIsGroupedFlattenedAndGoneThrough) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("cells", "Grid").Set("countX", 7);
    graph.Add("pair", "Vec2").Wire("x", "cells", "index").Set("y", 5);
    graph.Add("pairs", "Collect").Wire("value", "pair");
    graph.Add("threes", "Group").Wire("list", "pairs", "items").Set("size", 3);
    graph.Add("last", "Item").Wire("list", "threes");
    graph.Add("second", "Item").Wire("list", "threes").Set("index", 1);
    graph.Add("flat", "Flatten").Wire("list", "threes");
    graph.Add("made", "List").Wire("item[0]", "pairs", "count").Wire("item[1]", "second");
    graph.Add("each", "ForEachItem").Wire("list", "flat");
    graph.Add("more", "Add").Wire("a", "each", "item").Wire("b", "each", "index");
    graph.Add("buffer", "BufferBuilder").Set("layout", Value::List { Value::Members { { "name", "v" }, { "type", "eVec2" } } }).Wire("field.v", "more");
    runtime.Set(graph);
    for (int i = 0; i < 2; ++i) Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.ValueOf("pairs").Items()->size(), 14u) << "its numbers, one after another, as ever";
    EXPECT_EQ(runtime.ValueOf("threes", "count"), Value(3));
    EXPECT_EQ(runtime.ValueOf("last"), Value(Value::List { Value::List { 6, 5 } })) << "the last group has what is left";
    EXPECT_EQ(runtime.ValueOf("second").Items()->size(), 3u);
    EXPECT_EQ(runtime.ValueOf("flat"), runtime.ValueOf("pairs", "items"));
    EXPECT_EQ(runtime.ValueOf("made").Items()->front(), Value(7));
    EXPECT_EQ(runtime.ValueOf("buffer", "count"), Value(7)) << "an element of the buffer for each thing";
    EXPECT_EQ(runtime.EachOf("more"), "each");

    // Fewer of them: the list is another, and what is made of it.
    graph.Find("cells")->Set("countX", 4);
    graph.Find("second")->Set("index", 9);
    runtime.Set(graph);
    Frame();
    EXPECT_EQ(runtime.ValueOf("buffer", "count"), Value(4));
    EXPECT_NE(runtime.Status("second")->error.find("no thing 9"), std::string::npos) << runtime.Status("second")->error;
}

// A List `of` vectors has them typed on it, each made one — a number is all its parts — and an element of a buffer each.
TEST_F(FlowTest, AListOfVectorsIsTypedOnItsNode) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("wired", "Vec3").Set("x", 7).Set("y", 8).Set("z", 9);
    graph.Add("places", "List").Set("of", "Vec3").Set("item[0]", Value::List { 1, 2, 3 }).Set("item[2]", 4).Wire("item[10]", "wired");
    graph.Add("each", "ForEachItem").Wire("list", "places");
    graph.Add("buffer", "BufferBuilder").Set("layout", Value::List { Value::Members { { "name", "v" }, { "type", "eVec3" } } }).Wire("field.v", "each", "item");
    runtime.Set(graph);
    for (int i = 0; i < 2; ++i) Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.ValueOf("places"), Value(Value::List { Value::List { 1, 2, 3 }, Value::List { 4, 4, 4 }, Value::List { 7, 8, 9 } })) << "in order, no gap where one was taken out";
    EXPECT_EQ(runtime.ValueOf("buffer", "count"), Value(3));
}

// A loop of values in a loop of entities: the directions gone through for each light, the first Collect's list one for
// each light, the second's a list of those. What the first gives is each light's own, in a buffer as well.
TEST_F(FlowTest, ALoopOfValuesIsInALoopOfEntities) {
    auto& runtime = *scene->runtime;
    auto& world = scene->world;
    std::vector<kecs::Entity> lights;
    for (int i = 0; i < 3; ++i) {
        lights.push_back(world.Create());
        support::Give(world, lights.back(), "PointLight", { { "range", { 7.f } } });
        world.SetPosition(lights.back(), kecs::Vec3(static_cast<float>(i + 1), 0.f, 0.f));
    }
    Value::List faces;
    const std::array<std::array<int, 3>, 6> towards { { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } } };
    kgraph::Graph graph;
    auto& list = graph.Add("directions", "List").Set("of", "Vec3");
    for (std::size_t i = 0; i < 6; ++i) list.Set(std::format("item[{}]", i), Value::List { towards[i][0], towards[i][1], towards[i][2] });
    graph.Add("lamps", "ForEach").Set("component", "PointLight");
    graph.Add("direction", "ForEachItem").Wire("list", "directions");
    graph.Add("where", "Multiply").Wire("a", "lamps", "worldPosition").Set("b", 1);
    graph.Add("target", "Add").Wire("a", "where").Wire("b", "direction", "item");
    graph.Add("view", "View").Wire("position", "lamps", "worldPosition").Wire("target", "target");
    graph.Add("faces", "Collect").Wire("value", "view");
    graph.Add("targets", "Collect").Wire("value", "target");
    graph.Add("lights", "Collect").Wire("value", "faces", "items");
    graph.Add("spots", "Collect").Wire("value", "targets", "items");
    graph.Add("flat", "Flatten").Wire("list", "spots", "items");
    graph.Add("each", "ForEachItem").Wire("list", "flat");
    graph.Add("all", "BufferBuilder").Set("layout", Value::List { Value::Members { { "name", "v" }, { "type", "eVec3" } } }).Wire("field.v", "each", "item");
    runtime.Set(graph);
    for (int i = 0; i < 3; ++i) Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.ValueOf("faces", "count"), Value(6));
    EXPECT_EQ(runtime.ValueOf("lights", "count"), Value(3));
    const auto check = [&](const std::size_t many) {
        const Value spots = runtime.ValueOf("spots", "items"), views = runtime.ValueOf("lights", "items");
        ASSERT_TRUE(spots.Items() && views.Items());
        ASSERT_EQ(spots.Items()->size(), many);
        ASSERT_EQ(views.Items()->size(), many);
        for (std::size_t i = 0; i < many; ++i) {
            ASSERT_EQ((*spots.Items())[i].Items()->size(), 6u);
            ASSERT_EQ((*views.Items())[i].Items()->size(), 6u);
            for (std::size_t face = 0; face < 6; ++face)
                EXPECT_EQ((*(*spots.Items())[i].Items())[face], Value(Value::List { static_cast<double>(i + 1) + towards[face][0], towards[face][1], towards[face][2] })) << i << " " << face;
            for (std::size_t other = 0; other < i; ++other) EXPECT_NE((*views.Items())[i], (*views.Items())[other]);
        }
        EXPECT_EQ(runtime.ValueOf("all", "count"), Value(static_cast<double>(many * 6)));
    };
    check(3);
    EXPECT_EQ(runtime.EachOf("view"), "direction");
    EXPECT_EQ(runtime.EachOf("faces"), "lamps");
    EXPECT_EQ(runtime.EachOf("lights"), "");
    EXPECT_EQ(runtime.LoopAround("direction"), "lamps");
    EXPECT_EQ(runtime.LoopAround("each"), "");
    world.Destroy(lights.back());
    for (int i = 0; i < 2; ++i) Frame();
    check(2);
}

// A view wired from a loop of values is one view, which a Collect of it says; from a Repeat over the list, one each.
TEST_F(FlowTest, ACollectOfWhatIsMadeOnceSaysSo) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("lamps", "Grid").Set("countX", 2);
    graph.Add("every", "Collect").Wire("value", "lamps", "index");
    graph.Add("maps", "Image").Set("format", "eRGBA8_UNORM").Set("extent.x", 16).Set("extent.y", 16).Set("arrayLayers", 12);
    graph.Add("first", "Multiply").Wire("a", "lamps", "index").Set("b", 6);
    graph.Add("cube", "ImageView").Wire("image", "maps").Set("viewType", "eCube").Wire("baseArrayLayer", "first").Set("arrayLayerCount", 6);
    graph.Add("cubes", "Collect").Wire("value", "cube");
    runtime.Set(graph);
    Frame();
    EXPECT_NE(runtime.Status("cubes")->error.find("Repeat"), std::string::npos) << runtime.Status("cubes")->error;
    graph.Add("each", "Repeat").Wire("over", "every", "items");
    graph.Find("first")->Wire("a", "each", "index");
    runtime.Set(graph);
    for (int i = 0; i < 2; ++i) Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.ValueOf("cubes", "count"), Value(2));
}

// Which of several resources is chosen follows the number that chooses it, as the world changes it: an Item's, and a Switch's.
TEST_F(FlowTest, AResourceChosenByANumberOfTheWorldIsTheOneItSaysNow) {
    auto& runtime = *scene->runtime;
    auto& world = scene->world;
    const auto chooser = world.Create();
    support::Give(world, chooser, "PointLight", { { "range", { 0.f } } });
    kgraph::Graph graph;
    graph.Add("chooser", "Entity").Set("component", "PointLight");
    for (int i = 0; i < 2; ++i)
        graph.Add(std::format("image {}", i), "Image").Set("format", "eRGBA8_UNORM").Set("extent.x", 8 * (i + 1)).Set("extent.y", 8);
    graph.Add("both", "List").Wire("item[0]", "image 0").Wire("item[1]", "image 1");
    graph.Add("item", "Item").Wire("list", "both").Wire("index", "chooser", "field.range");
    graph.Add("switch", "Switch").Wire("option[0]", "image 0").Wire("option[1]", "image 1").Wire("index", "chooser", "field.range");
    graph.Add("view", "ImageView").Wire("image", "item");
    runtime.Set(graph);
    Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.ImageOf("item").Get(), runtime.ImageOf("image 0").Get());
    support::Give(world, chooser, "PointLight", { { "range", { 1.f } } });
    const auto views = runtime.Status("view")->builds;
    for (int i = 0; i < 3; ++i) Frame();
    EXPECT_EQ(runtime.ImageOf("item").Get(), runtime.ImageOf("image 1").Get());
    EXPECT_EQ(runtime.ImageOf("switch").Get(), runtime.ImageOf("image 1").Get());
    EXPECT_EQ(runtime.Status("view")->builds, views + 1) << "what is made of it is made of the other: once";
}

// Loops of values, three deep and the innermost's list another for each: `inside` says which is in which, and two that are
// in neither say so.
TEST_F(FlowTest, LoopsOfValuesAreInsideOneAnother) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("a", "Grid").Set("countX", 2);
    graph.Add("b", "Grid").Set("countX", 3).Wire("inside", "a", "index");
    graph.Add("tens", "Multiply").Wire("a", "a", "index").Set("b", 10);
    graph.Add("ab", "Add").Wire("a", "tens").Wire("b", "b", "index");
    graph.Add("row", "Collect").Wire("value", "ab");                 // of each a: [a0 a1 a2]
    graph.Add("c", "ForEachItem").Wire("list", "row", "items");      // gone through for each a
    graph.Add("more", "Add").Wire("a", "c", "item").Set("b", 1);
    graph.Add("again", "Collect").Wire("value", "more");
    graph.Add("table", "Collect").Wire("value", "again", "items");
    runtime.Set(graph);
    for (int i = 0; i < 3; ++i) Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.ValueOf("table", "items"), Value(Value::List { Value::List { 1, 2, 3 }, Value::List { 11, 12, 13 } }));

    graph.Find("b")->inputs.erase("inside");
    runtime.Set(graph);
    Frame();
    EXPECT_NE(runtime.Status("row")->error.find("neither inside the other"), std::string::npos) << runtime.Status("row")->error;
}

// A loop of nodes through a list has a turn for each thing in it, at once; a Zip goes through several, as far as the
// shortest; one `inside` another is there on each of its turns; and a Collect of what a loop made is a list again.
TEST_F(FlowTest, ALoopGoesThroughListsAndIsCollected) {
    auto& runtime = *scene->runtime;
    kgraph::Graph graph;
    graph.Add("rows", "Repeat").Set("count", 3);
    graph.Add("columns", "Repeat").Set("count", 2).Wire("inside", "rows", "index");
    graph.Add("ten", "Multiply").Wire("a", "rows", "index").Set("b", 10);
    graph.Add("cell", "Add").Wire("a", "ten").Wire("b", "columns", "index");
    graph.Add("row", "Collect").Wire("value", "cell");
    graph.Add("table", "Collect").Wire("value", "row", "items");
    graph.Add("over", "Repeat").Wire("over", "table", "items");
    graph.Add("sum", "Dot").Wire("a", "over", "item").Set("b", Value::List { 1, 1 });
    graph.Add("sums", "Collect").Wire("value", "sum");
    graph.Add("four", "Repeat").Set("count", 4);
    graph.Add("square", "Multiply").Wire("a", "four", "index").Wire("b", "four", "index");
    graph.Add("squares", "Collect").Wire("value", "square");
    graph.Add("both", "Zip").Wire("a", "sums", "items").Wire("b", "squares", "items");
    graph.Add("plus", "Add").Wire("a", "both", "a").Wire("b", "both", "b");
    graph.Add("all", "Collect").Wire("value", "plus");
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.TurnsOf("cell").size(), 6u);
    EXPECT_EQ(runtime.TurnsOf("row").size(), 3u) << "in the outer loop, once for all the inner's turns";
    EXPECT_EQ(runtime.ValueOf("table", "items"), Value(Value::List { Value::List { 0, 1 }, Value::List { 10, 11 }, Value::List { 20, 21 } }));
    EXPECT_EQ(runtime.ValueOf("sums"), Value(Value::List { 1, 21, 41 })) << "set, and there: no frame waited for";
    EXPECT_EQ(runtime.TurnsOf("plus").size(), 3u) << "as many as the shortest has";
    EXPECT_EQ(runtime.ValueOf("all"), Value(Value::List { 1, 22, 45 }));

    graph.Find("rows")->Set("count", 1);
    runtime.Set(graph);
    Frame();
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
    EXPECT_EQ(runtime.ValueOf("all"), Value(Value::List { 1 }));

    // What is no list, and one with nothing wired, say so.
    graph.Find("over")->Wire("over", "table", "count");
    graph.Find("both")->inputs.clear();
    runtime.Set(graph);
    Frame();
    ASSERT_NE(runtime.Status("over"), nullptr);
    EXPECT_NE(runtime.Status("over")->error.find("no list"), std::string::npos) << runtime.Status("over")->error;
    ASSERT_NE(runtime.Status("both"), nullptr);
    EXPECT_NE(runtime.Status("both")->error.find("wire one"), std::string::npos) << runtime.Status("both")->error;
}

// The point lights' shadow cubes, of lists: six cameras a light, collected; an image of as many layers; the cameras six at a
// time, and a cube view of the image for each six; those two together, a draw for each camera of each; and every cube read
// in one shader. A light come or gone is as many more or fewer of all of it.
TEST_F(FlowTest, LightsCamerasAreAnImagesLayersAndACubeEach) {
    auto& runtime = *scene->runtime;
    kecs::World& world = scene->world;
    const auto box = world.Create();
    world.Add<kgraph::Mesh>(box, { runtime.ResourceOf("$cube") });
    const auto lampAt = [&](const kecs::Vec3 place) {
        const auto lamp = world.Create();
        support::Give(world, lamp, "PointLight", { { "range", { 10.f } } });
        world.SetPosition(lamp, place);
        return lamp;
    };
    lampAt({ 0, 3, 0 });
    lampAt({ 3, 0, 0 });

    kgraph::Graph graph;
    // Each light, six cameras; all of them.
    graph.Add("lamps", "ForEach").Set("component", "PointLight").Set("repeat", 6);
    graph.Add("face", "CubeFace").Wire("face", "lamps", "turn");
    graph.Add("to", "Add").Wire("a", "lamps", "worldPosition").Wire("b", "face", "direction");
    graph.Add("look", "View").Wire("position", "lamps", "worldPosition").Wire("target", "to").Wire("up", "face", "up");
    graph.Add("lens", "Perspective").Set("fieldOfView", 90).Set("near", 0.05).Set("aspect", 1).Wire("far", "lamps", "field.range");
    graph.Add("camera", "MatrixMultiply").Wire("a", "lens").Wire("b", "look");
    graph.Add("cameras", "Collect").Wire("value", "camera");
    graph.Add("maps", "Image").Set("format", "eD32_SFLOAT").Set("extent.x", 64).Set("extent.y", 64).Wire("arrayLayers", "cameras", "count");
    // Six at a time, and a cube of each six.
    graph.Add("lights", "Group").Wire("list", "cameras", "items").Set("size", 6);
    graph.Add("light", "Repeat").Wire("over", "lights");
    graph.Add("first", "Multiply").Wire("a", "light", "index").Set("b", 6);
    graph.Add("cube", "ImageView").Wire("image", "maps").Set("viewType", "eCube").Wire("baseArrayLayer", "first").Set("arrayLayerCount", 6);
    graph.Add("cubes", "Collect").Wire("value", "cube");
    // Those together: each camera's draw into its layer, and the cube read.
    graph.Add("pair", "Zip").Wire("a", "lights").Wire("b", "cubes", "items");
    graph.Add("side", "Repeat").Wire("over", "pair", "a");
    graph.Add("layer", "MultiplyAdd").Wire("a", "pair", "index").Set("b", 6).Wire("c", "side", "index");
    graph.Add("layer view", "ImageView").Wire("image", "maps").Set("viewType", "e2D").Wire("baseArrayLayer", "layer").Set("arrayLayerCount", 1);
    graph.Add("target", "Framebuffer").Wire("depthStencil.view", "layer view").Set("depthStencil.depth", 1).Set("depthStencil.name", "depth").Set("depthStencil.which", "Depth");
    graph.Add("matrix", "BufferBuilder").Set("layout", Value::List { Value::Members { { "name", "m" }, { "type", "eMat4" } } }).Wire("field.m", "side", "item");
    graph.Add("shape", "Primitive");
    graph.Add("caster", "GraphicsPipeline").Set("stages", "eVertex").Set("vertex.module", "koral_shadow").Set("vertex.entry", "layerVertex")
        .Set("fragment.module", "koral_shadow").Set("fragment.entry", "shadowFragment").Wire("vertex.layout", "shape", "layout")
        .Wire("framebuffer", "target").Wire("param.maps", "matrix")
        .Set("depthStencilState", Value::Members { { "depthTestEnable", true }, { "depthWriteEnable", true }, { "depthCompareOp", "eLessOrEqual" } });
    graph.Add("everything", "Entities");
    graph.Add("solid", "Filter").Wire("entities", "everything").Set("with", Value::List { "Mesh" });
    graph.Add("cast", "Draw").Wire("pipeline", "caster").Wire("framebuffer", "target").Wire("mesh", "solid", "Mesh.mesh").Wire("push.model", "solid", "matrix").Set("push.layer", 0);
    graph.Add("ways", "List");
    graph.Add("down", "Vec3").Set("y", -1);
    graph.Add("left", "Vec3").Set("x", -1);
    graph.Find("ways")->Wire("item[0]", "down").Wire("item[1]", "left").Wire("item[2]", "left");
    graph.Add("way", "Item").Wire("list", "ways").Wire("index", "pair", "index");
    graph.Add("sampler", "Sampler").Set("minFilter", "eNearest").Set("magFilter", "eNearest").Set("addressModeU", "eClampToEdge").Set("addressModeV", "eClampToEdge");
    for (const char* name : { "ones", "alls" })
        graph.Add(name, "Buffer").Set("instanceCount", 256).Set("usage", Value::List { "eStorage", "eTransferSrc" });
    graph.Add("read one", "ComputePipeline").Set("compute.module", "cubesCheck").Set("compute.entry", "one").Wire("param.cube", "pair", "b")
        .Wire("param.sampler", "sampler").Wire("param.results", "ones");
    graph.Add("run one", "Dispatch").Wire("pipeline", "read one").Set("groups.x", 1).Set("groups.y", 1).Set("groups.z", 1).Wire("push.towards", "way").Wire("push.at", "pair", "index");
    graph.Add("whole", "ImageView").Wire("image", "maps").Set("viewType", "eCubeArray").Wire("arrayLayerCount", "cameras", "count");
    graph.Add("read all", "ComputePipeline").Set("compute.module", "cubesCheck").Set("compute.entry", "all").Wire("param.cubes", "whole")
        .Wire("param.sampler", "sampler").Wire("param.results", "alls");
    graph.Add("run all", "Dispatch").Wire("pipeline", "read all").Set("groups.x", 1).Set("groups.y", 1).Set("groups.z", 1);
    runtime.Set(graph);
    for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;

    const auto floats = [&](const char* id) {
        runtime.Watch(id);
        std::optional<kgraph::Peek> peek;
        for (int i = 0; i < 8; ++i) { Frame(); peek = runtime.Watched(id); }
        std::vector<float> out(64);
        if (peek && peek->bytes.size() >= 256) std::memcpy(out.data(), peek->bytes.data(), 256);
        return out;
    };
    const auto holds = [&](const std::size_t lights) {
        for (const auto& problem : runtime.Problems()) ADD_FAILURE() << problem;
        EXPECT_EQ(runtime.ValueOf("cameras", "count"), Value(6 * lights));
        EXPECT_EQ(runtime.ValueOf("maps", "arrayLayers"), Value(6 * lights)) << "a layer for each camera";
        EXPECT_EQ(runtime.TurnsOf("cube").size(), lights);
        EXPECT_EQ(runtime.TurnsOf("cast").size(), 6 * lights);
    };
    auto ones = floats("ones");
    holds(2);
    const auto alls = floats("alls");
    for (std::size_t light = 0; light < 2; ++light) {
        EXPECT_GT(ones[light * 2], 0.f);
        EXPECT_LT(ones[light * 2], 1.f) << light << ": the box is towards there";
        EXPECT_EQ(ones[light * 2 + 1], 1.f) << light << ": and nothing the other way";
        EXPECT_FLOAT_EQ(alls[light * 2], ones[light * 2]) << "the same, of all of them in one";
        EXPECT_FLOAT_EQ(alls[light * 2 + 1], 1.f);
    }

    // One more, and one fewer.
    const auto third = lampAt({ 4, 0, 0 });
    ones = floats("ones");
    holds(3);
    EXPECT_GT(ones[4], ones[2]) << "further off than the second";
    EXPECT_LT(ones[4], 1.f);
    world.Destroy(third);
    (void)floats("ones");
    holds(2);
}
