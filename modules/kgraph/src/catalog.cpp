//
// kgraph: the kinds of node. One a builder the framework describes, and the engine's own.
//

#include <kgraph/meshes.h>
#include <kgraph/catalog.h>
#include <kgraph/graph.h>
#include <kgraph/random.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <set>

#include <builderDescriptions.h>

#include "catalog_docs.h"
#include "expand.h"
#include "names.h"

namespace kgraph
{
    namespace {
        using kor::builders::Kind;

        std::string TypeText(const kor::builders::Type& type)
        {
            switch (type.kind) {
            case Kind::eBool: return "bool";
            case Kind::eInt:
            case Kind::eUInt:
            case Kind::eFloat: return "number";
            case Kind::eString: return "string";
            case Kind::eEnum: return std::format("enum {}", type.name);
            case Kind::eFlags: return std::format("flags {}", type.name);
            case Kind::eChoice: return std::format("choice {}", type.name);
            case Kind::eResource: return std::string(type.name);
            case Kind::eArray: return "vector";
            case Kind::eList: return "list";
            case Kind::eStruct: return std::format("struct {}", type.name);
            case Kind::eUnion: return "union";
            case Kind::eBytes: return "bytes";
            }
            return {};
        }

        Port PortOf(std::string name, const kor::builders::Field& field, const bool repeatable)
        {
            Port port;
            port.name = std::move(name);
            port.kind = field.type->kind == Kind::eResource ? PortKind::eResource : PortKind::eValue;
            port.type = TypeText(*field.type);
            port.repeatable = repeatable;
            port.builder = field.type;
            return port;
        }

        Port Number(std::string name, std::string doc = {}) { return { std::move(name), PortKind::eValue, "number", false, std::move(doc), nullptr }; }
        Port Any(std::string name, std::string doc = {}) { return { std::move(name), PortKind::eValue, "value", false, std::move(doc), nullptr }; }
        Port ResourcePort(std::string name, std::string kind, std::string doc = {}) { return { std::move(name), PortKind::eResource, std::move(kind), false, std::move(doc), nullptr }; }

        /**
         * What a number an input takes is kept within, for an editor, and how it is dragged: a whole number a builder
         * takes is dragged a unit at a time, and an unsigned one is none or more; and, by the node and the input — the
         * whole of one in parts as each of its parts — what makes sense of it. A size, a distance, a count that may be
         * a few or thousands, is dragged by so much of what it is.
         */
        void Limit(const std::string_view type, Port& port)
        {
            if (port.kind != PortKind::eValue) return;
            using kor::builders::Kind;
            if (port.builder && (port.builder->kind == Kind::eInt || port.builder->kind == Kind::eUInt)) port.integer = true;
            if (port.builder && port.builder->kind == Kind::eUInt) port.min = 0.f;
            // Of one in parts, the whole's: `extent.x` is an extent's.
            const std::string_view name = port.name;
            const bool part = name.size() > 2 && name[name.size() - 2] == '.' && std::string_view("xyzw").find(name.back()) != std::string_view::npos;
            const std::string_view whole = part ? name.substr(0, name.size() - 2) : name;
            // A count, an index, a level or a layer: whole, whatever node it is of.
            static const std::set<std::string_view> whole_ { "count", "countX", "countY", "countZ", "index", "face", "which", "repeat", "most", "each", "resolution", "mip", "layer", "layers",
                                                             "sourceMip", "destinationMip", "sourceLayer", "destinationLayer", "vertexCount", "firstVertex",
                                                             "vertexOffset", "instances", "firstInstance", "drawCount", "stride", "cullIndex", "tasks",
                                                             "groups", "groupSize", "size", "bytes", "offset", "range", "sourceOffset", "destinationOffset",
                                                             "sourceExtent", "destinationExtent", "bufferOffset", "bufferRowLength", "bufferImageHeight",
                                                             "imageOffset", "imageExtent", "indirectOffset", "countOffset", "stencilReference",
                                                             "stencilCompareMask", "stencilWriteMask", "clearStencil", "scissor" };
            static const std::set<std::string_view> anywhere { "count", "index", "face", "which" };
            struct Kept { float min, max; bool logarithmic = false; };
            constexpr float none = 0.f, any = std::numeric_limits<float>::infinity();
            constexpr bool log = true;
            // Of every Vec, IVec and UVec, the components: an unsigned one's none or more.
            if (type.starts_with("UVec") || type == "UInt") { port.min = 0.f; port.integer = true; }
            if (type.starts_with("IVec") || type == "Int") port.integer = true;
            static const std::map<std::pair<std::string_view, std::string_view>, Kept> known {
                // How big a resource is: at least one of it.
                { { "Image", "extent" }, { 1.f, 16384.f, log } }, { { "Image", "mipLevels" }, { 1.f, 16.f } }, { { "Image", "arrayLayers" }, { 1.f, 2048.f } },
                { { "Buffer", "instanceCount" }, { 1.f, any, log } }, { { "BufferBuilder", "count" }, { none, any, log } },
                { { "ImageView", "baseMipLevel" }, { none, 15.f } }, { { "ImageView", "mipLevelCount" }, { 1.f, 16.f } },
                { { "ImageView", "baseArrayLayer" }, { none, 2047.f } }, { { "ImageView", "arrayLayerCount" }, { 1.f, 2048.f } },
                { { "BufferView", "offset" }, { none, any } }, { { "BufferView", "range" }, { none, any, log } },
                { { "Sampler", "maxAnisotropy" }, { 1.f, 16.f, log } }, { { "Sampler", "mipLodBias" }, { -16.f, 16.f } },
                { { "Sampler", "minLod" }, { none, 1000.f } }, { { "Sampler", "maxLod" }, { none, 1000.f } },
                { { "GraphicsPipeline", "patchControlPoints" }, { 1.f, 32.f } }, { { "RayTracingPipeline", "maxRecursionDepth" }, { none, 31.f } },
                { { "Mesh", "vertexBuffer.binding" }, { none, 31.f } },
                { { "Framebuffer", "depthStencil.depth" }, { none, 1.f } }, { { "Framebuffer", "depthStencil.stencil" }, { none, 255.f } },
                // How many times, and which of them.
                { { "Repeat", "count" }, { 1.f, 4096.f } }, { { "Group", "size" }, { 1.f, any } }, { { "Item", "index" }, { none, any } }, { { "Grid", "countX" }, { none, any, log } }, { { "Grid", "countY" }, { none, any, log } }, { { "Grid", "countZ" }, { none, any, log } }, { { "ForEach", "repeat" }, { 1.f, 256.f } },
                { { "Element", "index" }, { none, any } }, { { "Switch", "index" }, { none, any } }, { { "CubeFace", "face" }, { none, 5.f } },
                { { "PointShadows", "most" }, { 1.f, any } }, { { "PointShadows", "each" }, { none, any } }, { { "PointShadows", "near" }, { 0.001f, any, log } },
                { { "SpotShadows", "most" }, { 1.f, any } }, { { "SpotShadows", "each" }, { none, any } }, { { "SpotShadows", "near" }, { 0.001f, any, log } },
                // What is drawn and run: none or more of it; a group, of one or more.
                { { "Draw", "vertexCount" }, { none, any, log } }, { { "Draw", "firstVertex" }, { none, any } }, { { "Draw", "vertexOffset" }, { -any, any } }, { { "Draw", "instances" }, { none, any, log } },
                { { "Draw", "firstInstance" }, { none, any } }, { { "Draw", "tasks" }, { none, any, log } }, { { "Draw", "indirectOffset" }, { none, any } },
                { { "Draw", "drawCount" }, { none, any, log } }, { { "Draw", "stride" }, { none, any } }, { { "Draw", "countOffset" }, { none, any } },
                { { "Draw", "clearDepth" }, { none, 1.f } }, { { "Draw", "clearStencil" }, { none, 255.f } }, { { "Draw", "lineWidth" }, { none, 64.f } },
                { { "Draw", "stencilReference" }, { none, 255.f } }, { { "Draw", "stencilCompareMask" }, { none, 255.f } },
                { { "Draw", "stencilWriteMask" }, { none, 255.f } }, { { "Draw", "cullIndex" }, { none, any } }, { { "Draw", "scissor" }, { none, any } },
                { { "Dispatch", "groups" }, { none, any, log } }, { { "Dispatch", "groupSize" }, { 1.f, 1024.f } }, { { "Dispatch", "indirectOffset" }, { none, any } },
                { { "TraceRays", "size" }, { 1.f, any, log } },
                // Copies: from somewhere inside, something big, of a level and a layer there are.
                { { "Blit", "sourceOffset" }, { none, any } }, { { "Blit", "destinationOffset" }, { none, any } },
                { { "Blit", "sourceExtent" }, { 1.f, any, log } }, { { "Blit", "destinationExtent" }, { 1.f, any, log } },
                { { "Blit", "sourceMip" }, { none, 15.f } }, { { "Blit", "destinationMip" }, { none, 15.f } },
                { { "Blit", "sourceLayer" }, { none, 2047.f } }, { { "Blit", "destinationLayer" }, { none, 2047.f } }, { { "Blit", "layers" }, { 1.f, 2048.f } },
                { { "Resolve", "sourceOffset" }, { none, any } }, { { "Resolve", "destinationOffset" }, { none, any } },
                { { "Resolve", "sourceExtent" }, { 1.f, any, log } }, { { "Resolve", "destinationExtent" }, { 1.f, any, log } },
                { { "Resolve", "sourceMip" }, { none, 15.f } }, { { "Resolve", "destinationMip" }, { none, 15.f } },
                { { "Resolve", "sourceLayer" }, { none, 2047.f } }, { { "Resolve", "destinationLayer" }, { none, 2047.f } }, { { "Resolve", "layers" }, { 1.f, 2048.f } },
                { { "CopyBuffer", "bytes" }, { none, any, log } }, { { "CopyBuffer", "sourceOffset" }, { none, any } }, { { "CopyBuffer", "destinationOffset" }, { none, any } },
                { { "ClearBuffer", "offset" }, { none, any } }, { { "ClearBuffer", "bytes" }, { none, any, log } },
                { { "CopyBufferToImage", "bufferOffset" }, { none, any } }, { { "CopyBufferToImage", "bufferRowLength" }, { none, any } },
                { { "CopyBufferToImage", "bufferImageHeight" }, { none, any } }, { { "CopyBufferToImage", "imageOffset" }, { none, any } },
                { { "CopyBufferToImage", "imageExtent" }, { 1.f, any, log } }, { { "CopyBufferToImage", "mip" }, { none, 15.f } },
                { { "CopyBufferToImage", "layer" }, { none, 2047.f } }, { { "CopyBufferToImage", "layers" }, { 1.f, 2048.f } },
                { { "CopyImageToBuffer", "bufferOffset" }, { none, any } }, { { "CopyImageToBuffer", "bufferRowLength" }, { none, any } },
                { { "CopyImageToBuffer", "bufferImageHeight" }, { none, any } }, { { "CopyImageToBuffer", "imageOffset" }, { none, any } },
                { { "CopyImageToBuffer", "imageExtent" }, { 1.f, any, log } }, { { "CopyImageToBuffer", "mip" }, { none, 15.f } },
                { { "CopyImageToBuffer", "layer" }, { none, 2047.f } }, { { "CopyImageToBuffer", "layers" }, { 1.f, 2048.f } },
                // Lenses: an angle of view that sees something, a plane in front of the eye, a picture some wide.
                { { "Perspective", "fieldOfView" }, { 1.f, 179.f } }, { { "Perspective", "aspect" }, { 0.01f, 100.f, log } },
                { { "Perspective", "near" }, { 0.0001f, any, log } }, { { "Perspective", "far" }, { 0.001f, any, log } },
                { { "Orthographic", "size" }, { 0.001f, any, log } }, { { "Orthographic", "aspect" }, { 0.01f, 100.f, log } },
                { { "Frustum", "near" }, { 0.0001f, any, log } }, { { "Frustum", "far" }, { 0.001f, any, log } },
                { { "Paraboloid", "near" }, { 0.0001f, any, log } }, { { "Paraboloid", "far" }, { 0.001f, any, log } },
                { { "ShadowCascades", "resolution" }, { 1.f, 16384.f, log } }, { { "ShadowCascades", "distance" }, { 0.01f, any, log } },
                { { "ShadowCascades", "lambda" }, { none, 1.f } },
                { { "Refract", "eta" }, { none, any } },
                // Numbers of a kind: one unsigned is none or more.
                { { "UInt", "value" }, { none, any } },
            };
            if (anywhere.contains(whole)) port.integer = true;
            if (const auto it = known.find({ type, whole }); it != known.end()) {
                if (whole_.contains(whole) && type != "Orthographic") port.integer = true;
                port.min = it->second.min;
                port.max = it->second.max;
                port.logarithmic = it->second.logarithmic;
            }
        }

        /**
         * Where each input of a type is in an inspector, and when it does anything: a Draw's in what it is about — what
         * is drawn, from what buffer, into what, how — a Sampler's likewise; a builder's struct a part of its own, and
         * what several inputs share the start of the name of (`color[].view`, `.load`, `.store`), a part of their own.
         */
        /**
         * How abstract a type is: by its category, but for those whose category says what they make rather than what
         * they are about — a pack of the scene's meshes is a resource, and about the scene.
         */
        /**
         * Exactly what each of a type's values is, where that is said: a number node's and a vector's, its parts' and what it
         * gives; a builder's argument of a number's kind. Not what takes any kind, nor a whole of parts.
         */
        void Shaped(NodeType& type)
        {
            const auto set = [](Port& port, const Shape shape) { if (!port.shape.Known()) port.shape = shape; };
            for (auto& port : type.inputs)
                if (port.kind == PortKind::eValue && port.builder) {
                    using kor::builders::Kind;
                    switch (port.builder->kind) {
                        case Kind::eBool: set(port, { Scalar::eBool, 1 }); break;
                        case Kind::eInt: set(port, { Scalar::eInt, 1 }); break;
                        case Kind::eUInt: set(port, { Scalar::eUInt, 1 }); break;
                        case Kind::eFloat: set(port, { port.builder->bits == 64 ? Scalar::eDouble : Scalar::eFloat, 1 }); break;
                        default: break;
                    }
                }
            const Shape whole = ShapeNamed(type.name);
            if (whole.Known() && type.category == "Values") {
                // Its parts, of its kind; a number node's value is the number.
                for (auto& port : type.inputs)
                    if (port.kind == PortKind::eValue && port.type == "number") set(port, { whole.scalar, 1 });
                for (auto& port : type.outputs)
                    if (port.name == "out") set(port, whole);
            }
            if (type.name == "Bool") {
                for (auto& port : type.inputs) set(port, { Scalar::eBool, 1 });
                for (auto& port : type.outputs) set(port, { Scalar::eBool, 1 });
            }
            if (type.name == "Color") {
                for (auto& port : type.inputs) set(port, { Scalar::eFloat, 4 });
                for (auto& port : type.outputs) set(port, { Scalar::eFloat, 4 });
            }
        }

        Level LevelOf(const NodeType& type)
        {
            static const std::set<std::string_view> scene { "MeshPack", "IndirectDraws", "Meshlets", "RayScene", "ShaderBuffer", "BufferBuilder", "ComponentBuffer" };
            if (scene.contains(type.name) || type.category == "Scene") return Level::eScene;
            if (type.category == "Functions") return type.name == "Function" ? Level::eTechnique : Level::eValue;   // its inputs and outputs are a function's ends
            if (type.category == "Passes") return Level::eCommand;
            if (type.category == "Resources" || type.category == "Pipelines") return type.name == "Reference" ? Level::eValue : Level::eResource;
            return Level::eValue;      // Values, Math, Vectors, Logic, Cameras, Flow
        }

        void Group(NodeType& type)
        {
            using V = Value;
            const auto set = [&](const std::string_view name, const std::string_view group, Port::Condition when = {}) {
                for (auto& port : type.inputs)
                    if (port.name == name || (port.name.size() > name.size() + 1 && port.name.starts_with(name) && port.name[name.size()] == '.'
                                              && port.name.size() == name.size() + 2)) {
                        port.group = std::string(group);
                        if (!when.input.empty()) port.when = when;
                    }
            };
            if (type.name == "Draw") {
                const Port::Condition drawn { "command", { V("eAuto"), V("eDraw"), V("eDrawIndexed") }, "for draws of vertices" };
                const Port::Condition indexed { "command", { V("eAuto"), V("eDrawIndexed") }, "for indexed draws" };
                const Port::Condition tasks { "command", { V("eAuto"), V("eDrawMeshTasks") }, "for draws of mesh tasks" };
                const Port::Condition indirect { "command", { V("eDrawIndirect"), V("eDrawIndexedIndirect"), V("eDrawIndirectCount"), V("eDrawIndexedIndirectCount"),
                                                              V("eDrawMeshTasksIndirect") }, "for indirect draws" };
                const Port::Condition counted { "command", { V("eDrawIndirectCount"), V("eDrawIndexedIndirectCount") }, "for draws counted by a buffer" };
                const Port::Condition depth { "depthTest", { V(true) }, "while its depth test is on" };
                const Port::Condition stencil { "stencilTest", { V(true) }, "while its stencil test is on" };
                for (const char* name : { "batched", "compacted" }) set(name, "What is drawn");
                for (const char* name : { "vertexCount", "firstVertex", "instances", "firstInstance" }) set(name, "What is drawn", drawn);
                set("vertexOffset", "What is drawn", indexed);
                set("tasks", "What is drawn", tasks);
                for (const char* name : { "indirect", "indirectOffset", "drawCount", "stride" }) set(name, "Indirect", indirect);
                for (const char* name : { "count", "countOffset" }) set(name, "Indirect", counted);
                for (const char* name : { "load", "colorLoad", "depthLoad", "stencilLoad", "colorStore", "depthStore", "stencilStore", "clearColor", "clearDepth", "clearStencil" })
                    set(name, "Attachments");
                for (const char* name : { "viewport", "scissor" }) set(name, "Viewport");
                for (const char* name : { "cullMode", "frontFace", "depthBias", "lineWidth", "rasterizerDiscard", "primitiveRestart" }) set(name, "Rasterization");
                set("depthTest", "Depth");
                for (const char* name : { "depthWrite", "depthCompare" }) set(name, "Depth", depth);
                set("stencilTest", "Stencil");
                for (const char* name : { "stencilReference", "stencilCompareMask", "stencilWriteMask" }) set(name, "Stencil", stencil);
                set("blendConstants", "Blending");
                for (const char* name : { "cull", "cullIndex", "idle", "whenChanged" }) set(name, "Culling");
                return;
            }
            if (type.name == "Dispatch") {
                for (const char* name : { "groups", "cover", "groupSize" }) set(name, "How many");
                for (const char* name : { "indirect", "indirectOffset" }) set(name, "Indirect");
                set("entities", "How many");
                return;
            }
            if (type.name == "Sampler") {
                for (const char* name : { "minFilter", "magFilter", "mipmapMode", "anisotropyEnable" }) set(name, "Filtering");
                set("maxAnisotropy", "Filtering", { "anisotropyEnable", { V(true) }, "while anisotropy is on" });
                for (const char* name : { "addressModeU", "addressModeV", "addressModeW" }) set(name, "Addressing");
                for (const char* name : { "mipLodBias", "minLod", "maxLod" }) set(name, "Level of detail");
                set("compareEnable", "Comparison");
                set("compareOp", "Comparison", { "compareEnable", { V(true) }, "while it compares" });
                return;
            }
            if (!type.builder) return;
            // A struct, a part of its own; what several share the start of the name of, likewise.
            std::map<std::string, int> prefixes;
            const auto prefixOf = [](const std::string& name) {
                const auto dot = name.find('.');
                if (dot == std::string::npos) return std::string();
                const std::string rest = name.substr(dot + 1);
                return rest.size() == 1 && std::string_view("xyzw").find(rest[0]) != std::string_view::npos ? std::string() : name.substr(0, dot);
            };
            for (const auto& port : type.inputs) if (const auto prefix = prefixOf(port.name); !prefix.empty()) ++prefixes[prefix];
            for (auto& port : type.inputs) {
                if (!port.group.empty()) continue;
                if (port.builder && port.builder->kind == kor::builders::Kind::eStruct) port.group = port.name;
                else if (const auto prefix = prefixOf(port.name); !prefix.empty() && prefixes[prefix] >= 3) port.group = prefix;
            }
        }

        /** The inputs a node of a type cannot do without: the rest are there to be asked for. */
        bool Essential(const std::string_view type, const std::string_view input)
        {
            static const std::map<std::string_view, std::set<std::string_view>> essential {
                { "Buffer", { "instanceCount" } },
                { "Image", { "format", "extent.x", "extent.y" } },
                { "ImageView", { "image" } },
                { "BufferView", { "buffer" } },
                { "Sampler", {} },
                { "Shader", { "entryPoint.module", "entryPoint.entry" } },
                { "Framebuffer", { "color[].view" } },
                { "Mesh", { "vertexBuffer.buffer", "vertexLayout" } },
                { "AccelerationStructure", { "mesh[]" } },
                { "ComputePipeline", { "compute.module", "compute.entry" } },
                { "GraphicsPipeline", { "stages", "vertex.module", "vertex.entry", "mesh.module", "mesh.entry",
                                        "fragment.module", "fragment.entry", "framebuffer" } },
                { "RayTracingPipeline", { "raygen.module", "raygen.entry" } },
            };
            const auto it = essential.find(type);
            return it != essential.end() && it->second.contains(input);
        }

        /** What an input is to begin with: what a new node has for the ones it needs, and what the rest are until they are set. */
        Value Initial(const std::string_view type, const std::string_view input)
        {
            using L = Value::List;
            using M = Value::Members;
            static const std::map<std::string_view, std::map<std::string_view, Value>> initial {
                { "Image", {
                    { "format", "eRGBA8_UNORM" }, { "extent.x", 512 }, { "extent.y", 512 }, { "extent.z", 1 }, { "type", "e2D" },
                    { "mipLevels", 1 }, { "arrayLayers", 1 }, { "sampleCount", "e1" },
                    { "isPerFrame", false }, { "sharedAcrossQueues", false } } },
                { "Buffer", {
                    { "instanceCount", 256 }, { "type", "eDeviceLocal" }, { "isPerFrame", false }, { "sharedAcrossQueues", false } } },
                { "ImageView", {
                    { "viewType", "e2D" }, { "baseMipLevel", 0 }, { "mipLevelCount", 1 }, { "baseArrayLayer", 0 }, { "arrayLayerCount", 1 },
                    { "componentMapping", L { "eIdentity", "eIdentity", "eIdentity", "eIdentity" } } } },
                { "Sampler", {
                    { "minFilter", "eLinear" }, { "magFilter", "eLinear" }, { "mipmapMode", "eLinear" }, { "addressModeU", "eRepeat" },
                    { "addressModeV", "eRepeat" }, { "addressModeW", "eRepeat" }, { "mipLodBias", 0 }, { "anisotropyEnable", false }, { "maxAnisotropy", 1 },
                    { "compareEnable", false }, { "compareOp", "eLess" }, { "minLod", 0 }, { "maxLod", 16 }, { "unnormalizedCoordinates", false } } },
                { "BufferView", { { "format", "eRGBA8_UNORM" }, { "offset", 0 } } },
                { "Framebuffer", {
                    { "color[].name", "color" }, { "depthStencil.which", "Depth" }, { "depthStencil.name", "depth" }, { "depthStencil.depth", 1 },
                    { "depthStencil.stencil", 0 }, { "resolveMode", "eNone" },
                    { "color[].clear", M { { "scalarType", "Float" }, { "components", 4 }, { "value", M { { "f", L { 0, 0, 0, 1 } } } } } } } },
                { "Mesh", { { "vertexBuffer.binding", 0 }, { "indexBuffer.indexType", "eUInt" } } },
                { "GraphicsPipeline", {
                    { "stages", "eVertex" }, { "patchControlPoints", 3 },
                    { "inputAssemblyState", M { { "topology", "eTriangleList" }, { "primitiveRestartEnable", false } } },
                    { "rasterizationState", M { { "polygonMode", "eFill" }, { "cullMode", L {} }, { "frontFace", "eCounterClockwise" }, { "lineWidth", 1 } } },
                    { "multisampleState", M { { "sampleCount", "e1" }, { "sampleShadingEnable", false }, { "minSampleShading", 1 } } },
                    { "depthStencilState", M { { "depthTestEnable", true }, { "depthWriteEnable", true }, { "depthCompareOp", "eLess" }, { "minDepth", 0 }, { "maxDepth", 1 } } },
                    { "colorBlendState", M { { "enableLogicOp", false }, { "logicOp", "eCopy" }, { "attachments", L {} }, { "blendConstants", L { 0, 0, 0, 0 } } } } } },
                { "RayTracingPipeline", { { "maxRecursionDepth", 1 } } },
                { "Bool", { { "value", false } } }, { "String", { { "value", "" } } },
                { "Float", { { "value", 0 } } }, { "Double", { { "value", 0 } } }, { "Int", { { "value", 0 } } }, { "UInt", { { "value", 0 } } },
                { "Vec2", { { "x", 0 }, { "y", 0 } } }, { "Vec3", { { "x", 0 }, { "y", 0 }, { "z", 0 } } }, { "Vec4", { { "x", 0 }, { "y", 0 }, { "z", 0 }, { "w", 0 } } },
                { "IVec2", { { "x", 0 }, { "y", 0 } } }, { "IVec3", { { "x", 0 }, { "y", 0 }, { "z", 0 } } }, { "IVec4", { { "x", 0 }, { "y", 0 }, { "z", 0 }, { "w", 0 } } },
                { "UVec2", { { "x", 0 }, { "y", 0 } } }, { "UVec3", { { "x", 0 }, { "y", 0 }, { "z", 0 } } }, { "UVec4", { { "x", 0 }, { "y", 0 }, { "z", 0 }, { "w", 0 } } },
                { "Color", { { "color", L { 1, 1, 1, 1 } } } },
                // What is worked out starts as something it can work out: an Add of nothing is 0 + 0, shown on the node.
                { "Add", { { "a", 0 }, { "b", 0 } } }, { "Subtract", { { "a", 0 }, { "b", 0 } } }, { "Multiply", { { "a", 1 }, { "b", 1 } } },
                { "Divide", { { "a", 1 }, { "b", 1 } } }, { "Min", { { "a", 0 }, { "b", 0 } } }, { "Max", { { "a", 0 }, { "b", 0 } } }, { "Mod", { { "a", 0 }, { "b", 1 } } },
                { "Negate", { { "a", 0 } } }, { "Abs", { { "a", 0 } } }, { "Floor", { { "a", 0 } } }, { "Ceil", { { "a", 0 } } }, { "Round", { { "a", 0 } } },
                { "Fract", { { "a", 0 } } }, { "Sign", { { "a", 0 } } }, { "Saturate", { { "a", 0 } } }, { "Sqrt", { { "a", 1 } } }, { "Exp", { { "a", 0 } } },
                { "Log", { { "a", 1 } } }, { "Sin", { { "a", 0 } } }, { "Cos", { { "a", 0 } } }, { "Tan", { { "a", 0 } } }, { "Radians", { { "a", 0 } } }, { "Degrees", { { "a", 0 } } },
                { "Clamp", { { "x", 0 }, { "min", 0 }, { "max", 1 } } }, { "Lerp", { { "a", 0 }, { "b", 1 }, { "t", 0.5 } } },
                { "Smoothstep", { { "edge0", 0 }, { "edge1", 1 }, { "x", 0.5 } } }, { "Step", { { "edge", 0.5 }, { "x", 0 } } }, { "Pow", { { "a", 1 }, { "b", 2 } } },
                { "Atan2", { { "y", 0 }, { "x", 1 } } },
                { "Length", { { "a", L { 1, 0, 0 } } } }, { "Normalize", { { "a", L { 1, 0, 0 } } } }, { "Dot", { { "a", L { 1, 0, 0 } }, { "b", L { 1, 0, 0 } } } },
                { "Cross", { { "a", L { 1, 0, 0 } }, { "b", L { 0, 1, 0 } } } }, { "Distance", { { "a", L { 0, 0, 0 } }, { "b", L { 1, 0, 0 } } } },
                { "Append", { { "a", L { 0, 0, 0 } }, { "b", 1 } } }, { "Slice", { { "of", L { 0, 0, 0 } }, { "first", 0 }, { "count", 1 } } },
                { "Less", { { "a", 0 }, { "b", 0 } } }, { "LessOrEqual", { { "a", 0 }, { "b", 0 } } }, { "Greater", { { "a", 0 }, { "b", 0 } } },
                { "GreaterOrEqual", { { "a", 0 }, { "b", 0 } } }, { "Equal", { { "a", 0 }, { "b", 0 } } }, { "NotEqual", { { "a", 0 }, { "b", 0 } } },
                { "Not", { { "a", false } } }, { "And", { { "a", false }, { "b", false } } }, { "Or", { { "a", false }, { "b", false } } }, { "Xor", { { "a", false }, { "b", false } } },
                { "Select", { { "condition", true }, { "a", 0 }, { "b", 0 } } }, { "Split", { { "vector", L { 0, 0, 0, 0 } } } },
                { "Primitive", { { "shape", "eCube" } } },
                { "VertexLayout", { { "attributes", L { M { { "semantic", "POSITION" }, { "type", "eFloat" }, { "count", 3 } } } } } },
                { "Clear", { { "color", L { 0, 0, 0, 1 } } } },
                { "Dispatch", { { "groups.x", 1 }, { "groups.y", 1 }, { "groups.z", 1 },
                                { "with", L {} }, { "without", L {} } } },
                { "Draw", { { "command", "eAuto" }, { "instances", 1 }, { "load", false }, { "with", L {} }, { "without", L {} }, { "vertexCount", 3 }, { "firstVertex", 0 },
                            { "tasks.x", 1 }, { "tasks.y", 1 }, { "tasks.z", 1 }, { "drawCount", 1 }, { "clearColor", L { 0, 0, 0, 1 } }, { "clearDepth", 1 },
                            { "depthTest", true }, { "depthWrite", true }, { "lineWidth", 1 }, { "depthBias", L { 0, 0, 0 } }, { "blendConstants", L { 0, 0, 0, 0 } } } },
                { "TraceRays", { { "size.x", 1 }, { "size.y", 1 }, { "size.z", 1 }, { "with", L {} }, { "without", L {} } } },
                { "Blit", { { "filter", "eNearest" } } }, { "Resolve", {} },
            };
            const auto of = initial.find(type);
            if (of == initial.end()) return {};
            const auto it = of->second.find(input);
            return it == of->second.end() ? Value {} : it->second;
        }

        /** Other words for a node type: what someone who does not know its name types to find it. */
        std::string Keywords(const std::string_view type)
        {
            static const std::map<std::string_view, std::string_view> keywords {
                { "Image", "texture render target picture attachment" }, { "ImageView", "texture view mip layer slice" },
                { "Buffer", "data uniform storage array memory" }, { "BufferView", "texel buffer view" },
                { "Sampler", "filter texture sampling wrap" }, { "Framebuffer", "render target attachments output" },
                { "Mesh", "geometry vertices indices model" }, { "Primitive", "cube sphere plane cylinder cone capsule torus quad triangle square box ball mesh geometry shape default" },
                { "AccelerationStructure", "ray tracing bvh blas tlas" },
                { "ComputePipeline", "compute shader kernel gpu program" }, { "GraphicsPipeline", "vertex fragment mesh shader material render program" },
                { "RayTracingPipeline", "ray tracing shader raygen hit miss" },
                { "Screen", "window swapchain present output backbuffer" },
                { "ScreenFramebuffer", "window swapchain present output backbuffer default render target draw screen" }, { "Reference", "alias link portal reroute" },
                { "Clear", "fill colour color wipe erase" }, { "Blit", "copy scale show present stretch resize" },
                { "Copy", "duplicate image transfer" }, { "CopyBuffer", "duplicate buffer transfer" }, { "Keep", "previous history last step frame before snapshot copy "
                                        "state ping pong" }, { "MeshBuffers", "mesh vertices indices triangles storage collider compute read" },
                { "GenerateMipmaps", "mip mipmap levels downsample" },
                { "Dispatch", "run compute execute kernel indirect" },
                { "Draw", "render rasterize mesh entities triangle fullscreen indirect instanced viewport scissor mesh tasks" },
                { "TraceRays", "ray tracing raygen rtx path trace" },
                                
                
                { "Entities", "all every world entity list each scene query" }, { "Entity", "one first single named camera sky sun component get find" }, { "Filter", "with without components tags keep query select entities meshes group groupby sort batch instances" },
                { "Selected", "picked selection outline entity id editor" }, { "FixedStep", "fixed step physics simulation time delta dt tick rate" }, { "Time", "time seconds elapsed clock delta dt animate" }, { "WriteBack", "read back readback entities transforms physics results gpu to cpu write" },
                { "ForEach", "each every all loop iterate list component lights ecs world query scene entities instances" },
                { "BufferBuilder", "ssbo struct storage structured uniform constant buffer layout fields instances array lights cameras pack" },
                { "ComponentBuffer", "ssbo struct storage structured buffer component fields entities lights cameras instances array pack" },
                { "ColorConvert", "colour color gamma srgb linear convert hsv hue saturation kelvin temperature luminance" },
                { "Any", "or reduce some components bool vector" }, { "All", "and reduce every components bool vector" },
                { "Jitter", "taa halton subpixel offset antialiasing temporal projection fsr dlss" }, { "LastFrame", "previous frame before history temporal value reprojection" },
                { "DeviceSupports", "feature capability mesh shader ray tracing fallback device gpu supports" },
                { "SceneBounds", "aabb box bounds extent size scene all entities min max radius" },
                { "WriteComponent", "set write field entity component value script" },
                { "DebugShapes", "debug draw lines box sphere frustum axes gizmo visualize cascades" },
                { "History", "previous last frame temporal taa feedback ping pong" },
                { "Readback", "read back gpu cpu value counter download async" },
                { "ComputePass", "compute shader kernel pipeline dispatch pass run" },
                { "RenderTarget", "image texture target render screen sized transient attachment" },
                { "QuatFromEuler", "quaternion rotation euler degrees" }, { "QuatFromAxisAngle", "quaternion rotation axis angle" },
                { "QuatToEuler", "quaternion rotation euler degrees" }, { "QuatToMatrix", "quaternion rotation matrix mat4" },
                { "QuatMultiply", "quaternion compose combine rotation" }, { "QuatInverse", "quaternion invert conjugate rotation" },
                { "QuatSlerp", "quaternion interpolate blend rotation spherical" }, { "QuatRotate", "quaternion rotate vector turn" },
                { "MeshPack", "pack merge combine batch meshes one mesh geometry indirect gpu driven bindless vertices indices" },
                { "Meshlets", "meshlet cluster mesh shader task shader amplification cull cone bounds nanite" },
                { "RayScene", "ray tracing raytracing tlas blas acceleration structure scene instances bvh rtx" },
                { "Function", "call subgraph group macro reuse function nodes as one" }, { "FunctionInput", "parameter argument port edge in" },
                { "FunctionOutput", "result return port edge out" },
                { "IndirectDraws", "indirect draw commands multi draw gpu driven culling batch instances drawcount args arguments" },
                { "View", "camera look at lookat eye target up view matrix" },
                { "Perspective", "camera projection lens field of view fov frustum reversed z infinite" },
                { "Orthographic", "ortho camera projection box parallel sun directional shadow 2d" },
                { "Frustum", "off-centre off-axis asymmetric projection stereo eye portal" },
                { "Oblique", "near plane clip mirror water reflection portal projection" },
                { "Paraboloid", "dual paraboloid hemisphere environment shadow point light projection" },
                { "CubeFace", "cube map face direction point light shadow environment probe six" },
                { "Collect", "gather list array all elements foreach values images views turns" },
                { "Zip", "loop for each pair together lists several parallel" }, { "ForEachItem", "loop for each list array items elements values" },
                { "List", "array several vector make" }, { "Item", "index list array at pick element nth" }, { "Group", "chunk batch split list by six several partition" },
                { "Flatten", "join concatenate lists one nested" },
                { "Bundle", "bundle struct record make pack group named values camera" }, { "Unbundle", "unbundle split unpack struct members fields" },
                { "ShadowCascades", "csm cascaded shadow map sun directional light matrices" },
                { "PointShadows", "cube map omnidirectional shadow point light lamp six faces matrices" },
                { "SpotShadows", "spot spotlight cone shadow map matrices torch flashlight" },
                { "ImageFile", "texture picture png jpg hdr environment map load import asset" },
                { "Script", "fill init initial data cpu generate noise table lut bytes texels code" },
                { "ScriptFunction", "script code function call kotlin csharp custom math expression formula method compute matrix" },
                { "ScriptPass", "script code record commands dispatch loop kotlin csharp custom pass" },
                { "Repeat", "loop for each times iterate count mip chain" }, { "Grid", "grid loop indices index cells rows columns instances scatter grass field x y z "
                                        "line lattice volume voxels 1d 2d 3d" }, { "Previous", "loop last turn before feedback chain" },
                { "Element", "loop index pick one turn result" }, { "Note", "comment text label remark annotate" }, { "Switch", "branch choose select if either option toggle" }, { "DebugView", "debug view visualize visualise buffer inspect scene view editor heat" },
                { "ShaderBuffer", "ssbo struct storage structured uniform constant buffer map fields entities array lights" },
                { "Append", "join concatenate vec4 combine" }, { "Slice", "part range sub list some numbers matrix of several cascade" }, { "MatrixMultiply", "mat4 transform compose" }, { "MatrixInverse", "mat4 invert" }, { "Pick", "select click id entity mouse read back" },
                { "DebugDraw", "gizmo lines helpers debug overlay" }, { "Resolve", "multisample msaa antialias samples" },
                { "ClearBuffer", "zero fill buffer reset" }, { "CopyBufferToImage", "upload texels buffer image transfer" },
                { "CopyImageToBuffer", "download read back texels image buffer transfer" },
                { "Bool", "boolean flag true false constant" }, { "String", "text name constant" },
                { "Color", "colour rgba picker constant" },
                { "Float", "number scalar constant value single real decimal f32" }, { "Double", "number scalar constant value real decimal f64 precise" },
                { "Int", "number integer whole constant value signed i32 count" }, { "UInt", "number integer whole unsigned constant value u32 count index" },
                { "Vec2", "vector float2 combine compose make uv size" }, { "Vec3", "vector float3 combine compose make position direction colour" },
                { "Vec4", "vector float4 combine compose make colour rgba plane" },
                { "IVec2", "vector int2 integer whole combine compose make offset" }, { "IVec3", "vector int3 integer whole combine compose make" },
                { "IVec4", "vector int4 integer whole combine compose make" },
                { "UVec2", "vector uint2 unsigned integer whole combine compose make size extent" }, { "UVec3", "vector uint3 unsigned integer whole combine compose make extent groups" },
                { "UVec4", "vector uint4 unsigned integer whole combine compose make" },
                { "Split", "break separate components xyz swizzle" },
                { "ImageExtent", "size width height resolution dimensions get" }, { "VertexLayout", "vertex format attributes input" },
                { "Add", "plus sum +" }, { "Subtract", "minus difference -" }, { "Multiply", "times product scale *" }, { "Divide", "over quotient /" },
                { "Mod", "modulo remainder wrap %" }, { "Pow", "power exponent" }, { "Sqrt", "square root" }, { "Lerp", "mix interpolate blend" },
                { "Clamp", "limit range" }, { "Saturate", "clamp 0 1" }, { "Smoothstep", "ease interpolate" }, { "Fract", "fractional part" },
                { "Length", "magnitude norm" }, { "Normalize", "unit direction" }, { "Dot", "inner product" }, { "Cross", "outer product perpendicular" },
                { "Select", "if choose branch ternary switch" }, { "Equal", "compare same ==" }, { "NotEqual", "compare different !=" },
                { "Less", "compare smaller <" }, { "Greater", "compare larger >" }, { "LessOrEqual", "compare <=" }, { "GreaterOrEqual", "compare >=" },
                { "And", "both logic &&" }, { "Or", "either logic ||" }, { "Not", "invert negate logic !" }, { "Xor", "either not both logic" },
                { "Radians", "degrees to radians angle convert" }, { "Degrees", "radians to degrees angle convert" },
                { "Atan2", "angle arctangent" }, { "Negate", "minus opposite" }, { "Abs", "absolute magnitude" },
                { "Asin", "arcsine angle inverse sine" }, { "Acos", "arccosine angle inverse cosine" }, { "Atan", "arctangent angle inverse tangent" },
                { "Sinh", "hyperbolic sine" }, { "Cosh", "hyperbolic cosine" }, { "Tanh", "hyperbolic tangent" }, { "Exp2", "power of two exponent" },
                { "Log2", "logarithm base 2" }, { "Log10", "logarithm base 10" }, { "InverseSqrt", "rsqrt reciprocal square root" },
                { "Trunc", "truncate integer part towards zero" }, { "Reciprocal", "one over inverse 1/x rcp" }, { "OneMinus", "invert complement 1-x" },
                { "InverseLerp", "unlerp inverse mix fraction between" }, { "Remap", "map range rescale fit convert" }, { "MultiplyAdd", "fma mad multiply add" },
                { "Reflect", "bounce mirror reflection vector" }, { "Refract", "refraction glass water snell vector" }, { "Project", "projection onto vector component along" },
                { "Constant", "pi tau e sqrt2 golden ratio phi number" }, { "MatrixTranspose", "mat4 transpose rows columns" },
                { "MatrixDeterminant", "mat4 determinant volume" }, { "MatrixTranslate", "mat4 translation move offset" },
                { "MatrixRotate", "mat4 rotation euler degrees turn" }, { "MatrixAxisAngle", "mat4 rotation axis angle turn" },
                { "MatrixScale", "mat4 scaling size" }, { "MatrixCompose", "mat4 trs transform position rotation scale model" },
                { "TransformPoint", "mat4 multiply point position project unproject" }, { "TransformPlane", "mat4 plane clip mirror water oblique" }, { "TransformDirection", "mat4 multiply direction vector normal" },
            };
            const auto it = keywords.find(type);
            return it == keywords.end() ? std::string() : std::string(it->second);
        }

        /** The icon of a node type: its own, or its kind's. A Material icon, by name. */
        std::string IconOf(const std::string_view type, const std::string_view category)
        {
            static const std::map<std::string_view, std::string_view> icons {
                // What is made.
                { "Image", "image" }, { "ImageView", "crop" }, { "Buffer", "storage" }, { "BufferView", "view_list" }, { "Sampler", "texture" },
                { "Framebuffer", "layers" }, { "Mesh", "category" }, { "Shader", "code" }, { "AccelerationStructure", "account_tree" },
                { "Primitive", "view_in_ar" }, { "ImageFile", "insert_photo" }, { "Script", "code" }, { "ScriptPass", "terminal" }, { "ScriptFunction", "data_object" }, { "Screen", "monitor" }, { "ScreenFramebuffer", "desktop_windows" }, { "Reference", "link" },
                { "VertexLayout", "reorder" }, { "ShaderBuffer", "table_chart" }, { "BufferBuilder", "view_module" }, { "RenderTarget", "wallpaper" }, { "ComponentBuffer", "dataset" }, { "MeshPack", "inventory_2" }, { "Meshlets", "grid_view" }, { "RayScene", "flare" }, { "Function", "functions" }, { "FunctionInput", "login" }, { "FunctionOutput", "logout" }, { "IndirectDraws", "format_list_numbered" },
                { "ComputePipeline", "memory" }, { "GraphicsPipeline", "brush" }, { "RayTracingPipeline", "flare" },
                // What is run.
                { "Clear", "format_color_reset" }, { "Blit", "open_in_full" }, { "Resolve", "blur_on" }, { "Copy", "content_copy" },
                { "CopyBuffer", "file_copy" }, { "Keep", "history" }, { "MeshBuffers", "data_array" }, { "ClearBuffer", "clear_all" }, { "CopyBufferToImage", "upload" }, { "CopyImageToBuffer", "download" },
                { "GenerateMipmaps", "photo_size_select_small" }, { "Dispatch", "play_arrow" }, { "TraceRays", "flare" }, { "Draw", "draw" },
                { "Pick", "touch_app" }, { "DebugDraw", "bug_report" }, { "History", "history_toggle_off" }, { "Readback", "download_for_offline" },
                { "ComputePass", "memory" }, { "DebugShapes", "pentagon" },
                // Values.
                { "Bool", "toggle_on" }, { "String", "text_fields" }, { "Color", "palette" },
                { "Float", "pin" }, { "Double", "pin" }, { "Int", "tag" }, { "UInt", "tag" },
                { "Vec2", "north_east" }, { "Vec3", "north_east" }, { "Vec4", "north_east" }, { "IVec2", "grid_4x4" }, { "IVec3", "grid_4x4" }, { "IVec4", "grid_4x4" },
                { "UVec2", "grid_4x4" }, { "UVec3", "grid_4x4" }, { "UVec4", "grid_4x4" },
                { "Constant", "tag" }, { "RandomDevice", "shuffle" }, { "ColorConvert", "palette" }, { "DeviceSupports", "developer_board" },
                { "Jitter", "grain" }, { "LastFrame", "skip_previous" }, { "Any", "rule" }, { "All", "rule" }, { "Split", "call_split" }, { "Append", "playlist_add" }, { "Slice", "content_cut" },
                { "ImageExtent", "aspect_ratio" }, { "Select", "alt_route" },
                // Cameras.
                { "View", "visibility" }, { "Perspective", "videocam" }, { "Orthographic", "crop_square" }, { "Frustum", "change_history" },
                { "Oblique", "flip" }, { "Paraboloid", "panorama_fish_eye" }, { "CubeFace", "view_in_ar" }, { "ShadowCascades", "wb_sunny" },
                { "PointShadows", "lightbulb" }, { "SpotShadows", "flashlight_on" },
                // The world.
                { "Entities", "public" }, { "Filter", "filter_alt" }, { "ForEach", "loop" }, { "Entity", "place" }, 
                { "Selected", "near_me" }, { "FixedStep", "timer" }, { "Time", "schedule" }, { "WriteBack", "move_down" }, { "Collect", "collections" }, { "SceneBounds", "fit_screen" }, { "WriteComponent", "edit" }, { "Bundle", "inventory_2" }, { "Unbundle", "unarchive" },
                // What is done more than once, and one of several ways.
                { "Repeat", "repeat" }, { "Zip", "join_inner" }, { "ForEachItem", "format_list_bulleted" }, { "List", "list" }, { "Item", "format_list_numbered" },
                { "Group", "view_module" }, { "Flatten", "playlist_add" }, { "Grid", "grid_on" }, { "Previous", "skip_previous" }, { "Element", "format_list_numbered" }, { "Switch", "call_split" }, { "DebugView", "visibility" },
                { "Note", "sticky_note_2" },
            };
            if (const auto it = icons.find(type); it != icons.end()) return std::string(it->second);
            if (type.starts_with("Matrix") || type.starts_with("Transform")) return "grid_on";
            if (type.starts_with("Random")) return "casino";
            if (type.starts_with("Quat")) return "3d_rotation";
            static const std::map<std::string_view, std::string_view> kinds {
                { "Math", "calculate" }, { "Vectors", "north_east" }, { "Logic", "rule" }, { "Cameras", "videocam" }, { "Values", "tune" },
                { "Passes", "play_arrow" }, { "Resources", "inventory_2" }, { "Pipelines", "memory" }, { "Scene", "public" }, { "Flow", "repeat" } };
            const auto kind = kinds.find(category);
            return kind == kinds.end() ? std::string("widgets") : std::string(kind->second);
        }

        std::vector<NodeType> Build()
        {
            std::vector<NodeType> types;

            // ---- one a builder ----------------------------------------------------------------------------------
            for (const auto& description : kor::builders::All()) {
                NodeType type;
                type.name = std::string(description.name);
                const bool pipeline = IsPipeline(description.name);
                type.category = pipeline ? "Pipelines" : "Resources";
                // Koral's own words are for whoever calls its builders in C++: Describe has the editor's.
                type.builder = &description;
                // A pipeline names its shaders itself: a Shader node still loads and runs, and is not offered.
                type.listed = description.name != "Shader";
                const auto add = [&](Port port, const std::string_view mode = {}) {
                    port.optional = !Essential(description.name, port.name);
                    port.mode = std::string(mode);
                    port.initial = Initial(description.name, port.name);
                    type.inputs.push_back(std::move(port));
                };
                if (description.name == "GraphicsPipeline") {
                    Port stages { "stages", PortKind::eValue, "string", false,
                                  "Which kind of shaders it uses. eVertex has a vertex shader, with optional tessellation and geometry shaders. eMesh has a mesh shader, "
                                  "with an optional task shader.", nullptr };
                    stages.choices = { "eVertex", "eMesh" };
                    add(std::move(stages));
                }
                if (description.name == "Image" || description.name == "Buffer") {
                    Port transient { "transient", PortKind::eValue, "bool", false,
                                     "Save memory by sharing it with other transient resources that are not needed at the same time. What it holds is lost at the end of "
                                     "the frame. It works for buffers on the GPU and 2D images with one layer.", nullptr };
                    add(std::move(transient));
                }
                for (const auto& field : description.constructor) add(PortOf(std::string(field.name), field, false));
                for (const auto& setting : description.settings) {
                    // A pipeline's bindings and constants are the engine's to give, from what is wired: its
                    // `param.` and `constant.` inputs stand for them.
                    if (pipeline && HiddenPipelineSetting(setting.name)) continue;
                    const std::string_view mode = pipeline ? StageMode(setting.name) : std::string_view {};
                    for (const auto& argument : setting.arguments) {
                        if (argument.type->kind == Kind::eBytes) continue;   // initial data is not a graph's to hold
                        if (!pipeline) { add(PortOf(InputName(setting, argument), argument, setting.repeatable)); continue; }
                        const std::string name = PipelineInputName(setting, argument);
                        if (!IsShader(argument)) { add(PortOf(name, argument, setting.repeatable), mode); continue; }
                        // A shader, by where it is: the module it is in and the function of it that is the entry point.
                        Port module { name + ".module", PortKind::eValue, "string", setting.repeatable,
                                      "The shader module: a .slang file among the project's shaders, by its name without the ending.", nullptr };
                        module.editor = "module";
                        Port entry { name + ".entry", PortKind::eValue, "string", setting.repeatable,
                                     "The function of the module that is this stage's entry point.", nullptr };
                        entry.editor = "entry";
                        add(std::move(module), mode);
                        add(std::move(entry), mode);
                        if (description.name == "ComputePipeline") {
                            Port element { name + ".element", PortKind::eValue, "string", false,
                                           "Only for the sorting shaders (koral_compare_sort): the type they sort. float, uint, or a struct that implements IComparable, "
                                        "written as module.Type.", nullptr };
                            element.optional = true;
                            add(std::move(element), mode);
                        }
                    }
                }
                type.outputs.push_back(ResourcePort("out", std::string(description.result)));
                types.push_back(std::move(type));
            }

            // ---- values, and what is worked out from them ---------------------------------------------------------
            const auto optional = [](Port port) { port.optional = true; return port; };
            const auto hinted = [](Port port, std::string editor) { port.editor = std::move(editor); return port; };
            const auto chosen = [](Port port, std::vector<std::string> choices) { port.choices = std::move(choices); return port; };
            const auto value = [&](std::string name, std::vector<Port> inputs, std::string out, std::string doc) {
                types.push_back({ std::move(name), "Values", std::move(inputs), { { "out", PortKind::eValue, std::move(out), false, {}, nullptr } }, std::move(doc), nullptr });
            };
            value("Float", { Number("value") }, "number", "A 32-bit floating point number, as a shader's `float`: about seven digits.");
            value("Double", { Number("value") }, "number", "A 64-bit floating point number, as a shader's `double`.");
            value("Int", { Number("value") }, "number", "A 32-bit whole number, as a shader's `int`. A fraction is dropped, and a number too big is kept within what an int holds.");
            value("UInt", { Number("value") }, "number", "A 32-bit whole number that is never negative, as a shader's `uint`. A fraction is dropped, and a negative number becomes 0.");
            value("Bool", { { "value", PortKind::eValue, "bool", false, {}, nullptr } }, "bool", "True or false.");
            value("String", { { "value", PortKind::eValue, "string", false, {}, nullptr } }, "string", "A piece of text.");
            // Vectors of a size and a kind, as a shader declares them: float2 to float4, int2 to int4, uint2 to uint4.
            for (const auto& [kind, what] : { std::pair { "Vec", "floats" }, { "IVec", "whole numbers" }, { "UVec", "whole numbers that are never negative" } })
                for (int size = 2; size <= 4; ++size) {
                    std::vector<Port> components;
                    for (int i = 0; i < size; ++i) components.push_back(Number(std::string(1, "xyzw"[i])));
                    value(std::format("{}{}", kind, size), std::move(components), "vector", std::format("A vector of {} {}.", size, what));
                }
            value("Color", { hinted({ "color", PortKind::eValue, "vector", false, "Red, green, blue, alpha.", nullptr }, "color") }, "vector",
                  "A colour, chosen with a colour picker. It gives four numbers: red, green, blue and alpha.");
            const std::pair<const char*, const char*> two[] {
                { "Add", "Adds two values: a + b." }, { "Subtract", "Subtracts b from a." }, { "Multiply", "Multiplies two values: a * b." }, { "Divide", "Divides a by b." }, { "Min", "The smaller of two values." },
                { "Max", "The larger of two values." }, { "Pow", "Raises a to the power of b." }, { "Mod", "The remainder of a divided by b. Use it to wrap a value that keeps growing." } };
            for (const auto& [name, doc] : two)
                value(name, { Any("a"), Any("b") }, "value", std::string(doc) + " Works on numbers and on vectors, component by component. A number used with a vector applies to every component.");
            const std::pair<const char*, const char*> one[] {
                { "Negate", "Changes the sign of a value." }, { "Abs", "The absolute value: without its sign." }, { "Floor", "Rounds down to a whole number." }, { "Ceil", "Rounds up to a whole number." },
                { "Round", "Rounds to the nearest whole number." }, { "Fract", "The fractional part of a value: 0.25 for 3.25." }, { "Sign", "The sign of a value: -1 below zero, 0 at zero, 1 above it." },
                { "Saturate", "Keeps a value between 0 and 1." }, { "Sqrt", "The square root of a value." }, { "Exp", "e raised to the power of a value." }, { "Log", "The natural logarithm (base e) of a value." },
                { "Sin", "The sine of an angle in radians." }, { "Cos", "The cosine of an angle in radians." }, { "Tan", "The tangent of an angle in radians." },
                { "Radians", "Converts degrees to radians." }, { "Degrees", "Converts radians to degrees." } };
            for (const auto& [name, doc] : one) value(name, { Any("a") }, "value", std::string(doc) + " Works on a number, or on each component of a vector.");
            value("Clamp", { Any("x"), Any("min"), Any("max") }, "value", "Keeps x between min and max. Below min it gives min, above max it gives max.");
            value("Lerp", { Any("a"), Any("b"), Any("t") }, "value", "Blends from a to b. It gives a when t is 0, b when t is 1, and a mix in between.");
            value("Smoothstep", { Any("edge0"), Any("edge1"), Any("x") }, "value", "A smooth ramp from 0 to 1 as x goes from edge0 to edge1. It is 0 below edge0 and 1 above edge1.");
            value("Step", { Any("edge"), Any("x") }, "value", "0 when x is below edge, otherwise 1.");
            value("Atan2", { Any("y"), Any("x") }, "value", "The angle of the point (x, y) round the origin, in radians. It is 0 along +x and runs from -pi to pi.");
            value("Length", { Any("a") }, "number", "The length of a vector.");
            value("Normalize", { Any("a") }, "vector", "The same direction as a vector, with a length of 1.");
            value("Dot", { Any("a"), Any("b") }, "number", "The dot product of two vectors. For two vectors of length 1 it is the cosine of the angle between them.");
            value("Cross", { Any("a"), Any("b") }, "vector", "The cross product of two 3D vectors: a vector perpendicular to both.");
            value("Distance", { Any("a"), Any("b") }, "number", "The distance between two points.");
            for (const char* name : { "Less", "LessOrEqual", "Greater", "GreaterOrEqual" }) value(name, { Any("a"), Any("b") }, "value", {});
            value("Equal", { Any("a"), Any("b") }, "bool", "True when a and b are the same. Two vectors are equal when every component is.");
            value("NotEqual", { Any("a"), Any("b") }, "bool", "True when a and b are different.");
            const Port flag { "a", PortKind::eValue, "bool", false, {}, nullptr };
            Port other = flag;
            other.name = "b";
            value("Not", { flag }, "bool", "Turns true into false, and false into true.");
            value("And", { flag, other }, "bool", "True when both a and b are true.");
            value("Or", { flag, other }, "bool", "True when a, b or both are true.");
            value("Xor", { flag, other }, "bool", "True when exactly one of a and b is true.");
            value("Any", { Any("a") }, "bool", "True when at least one component is true. Use it after comparing two vectors.");
            value("All", { Any("a") }, "bool", "True when every component is true. Use it after comparing two vectors.");
            value("Select", { Any("condition"), Any("a"), Any("b") }, "value", "Gives a when the condition is true and b when it is false. When the condition comes from "
                                        "comparing two vectors, each component is chosen separately.");
            value("Split", { { "vector", PortKind::eValue, "vector", false, {}, nullptr } }, "vector", "Splits a vector into its components: x, y, z and w.");
            for (const char* part : { "x", "y", "z", "w" }) types.back().outputs.push_back({ part, PortKind::eValue, "number", false, {}, nullptr });
            value("ImageExtent", { ResourcePort("image", "Image") }, "vector", "The size of an image: its width, height and depth in pixels.");
            value("Append", { Any("a"), Any("b") }, "list", "Joins two values into one longer list: the numbers of a, then those of b. A colour of three and an alpha make a vector of four.");
            value("Slice", { Any("of"), Number("first"), Number("count") }, "list", "Takes some consecutive numbers out of a list: `count` of them, starting at `first`. "
                                        "For example, matrix i in a list of matrices is 16 numbers starting at 16 * i.");
            value("MatrixMultiply", { Any("a"), Any("b") }, "matrix", "Multiplies two 4x4 matrices. The result applies b first, then a.");
            value("MatrixInverse", { Any("a") }, "matrix", "The inverse of a 4x4 matrix: the one that undoes it.");
            // More of what is worked out of numbers, a component at a time.
            const std::pair<const char*, const char*> more[] {
                { "Asin", "The arcsine: the angle in radians that has this sine." }, { "Acos", "The arccosine: the angle in radians that has this cosine." },
                { "Atan", "The arctangent: the angle in radians that has this tangent." }, { "Sinh", "The hyperbolic sine of a value." }, { "Cosh", "The hyperbolic cosine of a value." },
                { "Tanh", "The hyperbolic tangent of a value." }, { "Exp2", "2 raised to the power of a value." }, { "Log2", "The base 2 logarithm of a value." },
                { "Log10", "The base 10 logarithm of a value." }, { "InverseSqrt", "1 divided by the square root of a value." }, { "Trunc", "Rounds towards zero, dropping the fraction." },
                { "Reciprocal", "1 divided by a value." }, { "OneMinus", "1 minus a value." } };
            for (const auto& [name, doc] : more) value(name, { Any("a") }, "value", std::string(doc) + " Works on a number, or on each component of a vector.");
            value("InverseLerp", { Any("a"), Any("b"), Any("value") }, "value", "Where a value lies between a and b: 0 at a, 1 at b. It is the reverse of Lerp, and is not kept between 0 and 1.");
            value("Remap", { Any("value"), Any("fromMin"), Any("fromMax"), Any("toMin"), Any("toMax") }, "value",
                  "Converts a value from one range to another: fromMin becomes toMin, and fromMax becomes toMax. A value outside the first range lands outside the "
                  "second; add a Clamp to prevent that.");
            value("MultiplyAdd", { Any("a"), Any("b"), Any("c") }, "value", "Computes a * b + c.");
            value("Reflect", { Any("incident"), Any("normal") }, "vector", "The direction `incident` takes after bouncing off a surface. `normal` must have a length of 1.");
            value("Refract", { Any("incident"), Any("normal"), Number("eta") }, "vector",
                  "The direction `incident` takes after entering a surface, bent by the change of material. Both directions must have a length of 1. It gives zero when all the light is reflected.");
            value("Project", { Any("a"), Any("onto") }, "vector", "The projection of one vector onto another: the part of a that points along `onto`.");
            value("Constant", { chosen({ "value", PortKind::eValue, "string", false, "ePi, eTau (two pi), eE, eSqrt2, ePhi (the golden ratio).", nullptr },
                                       { "ePi", "eTau", "eE", "eSqrt2", "ePhi" }) }, "number", "A mathematical constant: pi, two pi, e, the square root of 2 or the golden ratio.");
            types.back().inputs.front().initial = Value("ePi");
            {
                // ---- random numbers: a node for each distribution, of the kind of what it is wired to ---------------------
                std::vector<std::string> kinds { "Auto", "Float", "Double", "Int", "UInt", "Vec2", "Vec3", "Vec4", "IVec2", "IVec3", "IVec4", "UVec2", "UVec3", "UVec4" };
                for (const std::string_view name : random::DistributionNames()) {
                    const random::Distribution distribution = *random::DistributionNamed(name);
                    Port kind = chosen({ "type", PortKind::eValue, "string", false, "The type of number to give. Auto matches the input it is wired to, or gives a Float. "
                                        "Each component of a vector is drawn separately. Whole numbers are rounded to the nearest, except in RandomUniform, where each is equally likely.", nullptr },
                                       kinds);
                    kind.initial = Value("Auto");
                    Port seed = Number("seed", "The same seed always gives the same numbers, on any machine. Wire a RandomDevice here for different ones each time.");
                    seed.initial = Value(0);
                    seed.integer = true;
                    seed.min = 0.f;
                    seed.shape = { Scalar::eUInt, 1 };
                    std::vector<Port> inputs { std::move(kind), std::move(seed) };
                    for (const auto& input : random::InputsOf(distribution)) {
                        Port port = Any(std::string(input.name), std::string(input.doc) + " One number, or a vector with one for each component.");
                        port.initial = Value(input.initial);
                        if (input.name == "trials") port.integer = true;
                        if (input.name == "trials" || input.name == "successes") port.min = 0.f;
                        inputs.push_back(std::move(port));
                    }
                    types.push_back({ std::string(random::NodeOf(distribution)), "Random", std::move(inputs),
                                      { { "out", PortKind::eValue, "value", false, "The random number, or a vector of them.", nullptr } },
                                      std::string(random::DocOf(distribution)) + " It is chosen once, not every frame, and the same seed always gives the same number.",
                                      nullptr });
                    types.back().keywords = std::format("random rng noise seed chance distribution {}", random::KeywordsOf(distribution));
                }
                Port draw = Number("draw", "Change this number to get a new seed. Otherwise the seed stays the same while the graph runs.");
                draw.initial = Value(0);
                draw.integer = true;
                draw.optional = true;
                types.push_back({ "RandomDevice", "Random", { std::move(draw) },
                                  { { "out", PortKind::eValue, "number", false, "The seed, a whole number.", nullptr } },
                                  "An unpredictable seed for the Random nodes. It is different each time the graph is opened, and stays the same while it runs.", nullptr });
                types.back().outputs.front().shape = { Scalar::eUInt, 1 };
                types.back().keywords = "random device seed entropy true hardware nondeterministic unpredictable";
            }
            value("MatrixTranspose", { Any("a") }, "matrix", "A 4x4 matrix with its rows and columns swapped.");
            value("MatrixDeterminant", { Any("a") }, "number", "The determinant of a 4x4 matrix: how much it scales volumes. It is negative when the matrix mirrors, and 0 when it has no inverse.");
            value("MatrixTranslate", { Any("offset") }, "matrix", "A 4x4 matrix that moves points by an offset.");
            value("MatrixRotate", { Any("rotation") }, "matrix", "A 4x4 matrix that rotates by three angles in degrees, in the same order as an entity's rotation.");
            value("MatrixAxisAngle", { Any("axis"), Number("angle") }, "matrix", "A 4x4 matrix that rotates round an axis by an angle in degrees.");
            value("MatrixScale", { Any("scale") }, "matrix", "A 4x4 matrix that scales, by one number in every direction or by a vector of three.");
            value("MatrixCompose", { Any("position"), Any("rotation"), Any("scale") }, "matrix",
                  "A 4x4 matrix made from a position, a rotation in degrees and a scale. It is the same matrix an entity with that transform has.");
            value("TransformPoint", { Any("matrix"), Any("point") }, "vector", "A point transformed by a 4x4 matrix. The result is divided by its w, so a view-projection "
                                        "matrix gives the point's place on the screen.");
            value("TransformDirection", { Any("matrix"), Any("direction") }, "vector", "A direction transformed by a 4x4 matrix. It is rotated and scaled but not moved. "
                                        "For a surface normal, use the normalMatrix instead.");
            value("TransformPlane", { Any("matrix"), Any("plane") }, "vector",
                  "A plane (a, b, c, d) transformed by a 4x4 matrix. Give it a View's matrix to have a plane of the world as the camera sees it, which is what Oblique takes.");
            {
                const auto in = [&](std::string name, std::string type, std::string doc) {
                    Port port { std::move(name), PortKind::eValue, std::move(type), false, std::move(doc), nullptr };
                    port.optional = true;
                    return port;
                };
                const auto number = [&](std::string name, std::string doc, const double initial) {
                    Port port = in(std::move(name), "number", std::move(doc));
                    port.initial = Value(initial);
                    return port;
                };
                // ---- what a camera is: a view, from where it is towards where it looks, and a lens --------------------
                // None of them knows of a camera or a light: what they are given is numbers, from whatever holds them.
                Port main = in("main", "bool", "Whether this is the scene's main camera. In the editor, the editor's own camera takes its place, and gizmos are drawn with it.");
                main.initial = Value(false);
                Port up = in("up", "vector", "Which way is up: (0, 1, 0) when not given. Wire an entity's `up` for a camera that can roll.");
                types.push_back({ "View", "Cameras",
                                  { in("position", "vector", "Where the camera is: the origin when not given. Usually an entity's `worldPosition`."),
                                    in("target", "vector", "The point to look at. When not given, it looks along -z. For an entity, add its `forward` to its `worldPosition`."),
                                    std::move(up), main },
                                  { { "out", PortKind::eValue, "matrix", false, "The view matrix: from the world to the camera.", nullptr },
                                    in("view", "matrix", "The view matrix: from the world to the camera."),
                                    in("inverseView", "matrix", "The inverse of the view matrix: from the camera back to the world."),
                                    in("position", "vector", "The camera's position."), in("forward", "vector", "The direction the camera looks, with a length of 1."),
                                    in("up", "vector", "The camera's up direction."), in("right", "vector", "The camera's right direction.") },
                                  "A view matrix: the world as seen from a position, looking at a target. When `main` is on, the editor's own camera replaces it in the scene view.", nullptr });
                // What each lens gives: its projection, and nothing of where it is seen from — a MatrixMultiply of it and a
                // View's matrix is the two as one. The main one is the scene's: what the editor's gizmos go by, and for a
                // Perspective, the editor's own lens in its place.
                const auto lens = [&](std::string name, std::vector<Port> inputs, std::string doc, std::vector<Port> outputs = {}, const bool flips = true) {
                    if (flips) {
                        Port lensMain = in("main", "bool", "Whether this is the main camera's projection, which the editor's gizmos use. For a Perspective, the editor's "
                                        "own field of view, near and far take its place in the scene view.");
                        lensMain.initial = Value(false);
                        inputs.push_back(std::move(lensMain));
                        Port flip = in("flipY", "bool", "Whether y points down, as Vulkan expects: true when not given. Turn it off for an OpenGL-style projection.");
                        flip.initial = Value(true);
                        inputs.push_back(std::move(flip));
                    }
                    std::vector<Port> all {
                        { "out", PortKind::eValue, "matrix", false, "The projection matrix.", nullptr },
                        in("projection", "matrix", "The projection matrix. Depth is 0 at the near plane and 1 at the far one."),
                        in("inverseProjection", "matrix", "The inverse of the projection matrix.") };
                    for (auto& port : outputs) all.push_back(std::move(port));
                    types.push_back({ std::move(name), "Cameras", std::move(inputs), std::move(all), std::move(doc), nullptr });
                };
                const auto aspect = [&] { return number("aspect", "Width divided by height. Use a Screen's `aspect` for a picture the size of the window.", 1); };
                lens("Perspective",
                     { number("fieldOfView", "The vertical field of view, in degrees.", 60), aspect(),
                       number("near", "The distance of the near plane: nothing closer is seen.", 0.1), number("far", "The distance of the far plane: nothing further is seen. 0 for no limit.", 100),
                       in("reversedZ", "bool", "Reversed depth: 1 at the near plane and 0 at the far one. It is much more precise far away. Clear depth to 0 and compare with eGreater.") },
                     "A perspective projection: things further away look smaller. When `main` is on, the editor's own field of view, near and far replace these in the scene view.",
                     { in("fieldOfView", "number", "The vertical field of view, in degrees."), in("aspect", "number", {}), in("near", "number", {}), in("far", "number", {}) });
                lens("Orthographic",
                     { in("left", "number", "The left edge of the box it sees. When not given, the box is centred."), in("right", "number", {}),
                       in("bottom", "number", {}), in("top", "number", {}),
                       number("size", "The height of the box, when its edges are not given. Its width is the height times the aspect.", 10), aspect(),
                       number("near", "The distance of the near plane. It can be negative, to see things behind the camera.", 0), number("far", "The distance of the far plane: nothing further is seen.", 100) },
                     "A projection without perspective: things keep their size at any distance. Use it for a sun's shadow map, a map or a 2D view.",
                     { in("near", "number", {}), in("far", "number", {}) });
                lens("Frustum",
                     { number("left", "The left edge of the near plane.", -0.1), number("right", {}, 0.1), number("bottom", {}, -0.1), number("top", {}, 0.1),
                       number("near", "The distance of the near plane, where the four edges are measured.", 0.1), number("far", "The distance of the far plane: nothing further is seen.", 100) },
                     "A perspective projection that can be off-centre, given by the four sides of its near plane. Use it for one eye of a stereo pair, one tile of a larger picture or a portal.",
                     { in("near", "number", {}), in("far", "number", {}) });
                lens("Oblique",
                     { in("projection", "matrix", "The projection to change, from a Perspective or an Orthographic."),
                       in("plane", "vector", "The plane to use as the near plane, as (a, b, c, d), in the camera's space: use TransformPlane with the view matrix. What "
                                        "is on the side where ax + by + cz + d is positive is kept, and the camera must be on the other side.") },
                     "A projection whose near plane is replaced by a plane you choose. Use it for a mirror or a water surface, to leave out what is behind it.", {}, false);
                types.push_back({ "Paraboloid", "Cameras",
                                  { number("near", "The distance of the near plane: nothing closer is seen.", 0.1), number("far", "The distance of the far plane: nothing further is seen.", 100),
                                    chosen(in("hemisphere", "string", "Which half to draw: eFront, the way the view looks, or eBack, the opposite."), { "eFront", "eBack" }) },
                                  { { "out", PortKind::eValue, "vector", false, "The same values as `params`.", nullptr },
                                    { "params", PortKind::eValue, "vector", false, "Four numbers for the shader: near, far, 1 / (far - near), and 1 for the front or -1 for the back.", nullptr },
                                    { "turn", PortKind::eValue, "matrix", false, "A matrix that turns the view to face the chosen half. Multiply it by the View's matrix.", nullptr },
                                    in("near", "number", {}), in("far", "number", {}) },
                                  "The values a shader needs to draw half of everything around a point into one picture. A front half and a back half make a "
                                  "dual-paraboloid map. The vertex shader does the bending, using a view and `params`.", nullptr });
                types.back().inputs[2].initial = Value("eFront");
                types.push_back({ "CubeFace", "Cameras", { number("face", "Which face, 0 to 5: +x, -x, +y, -y, +z, -z. It is also the layer to draw into.", 0),
                                                           in("position", "vector", "The centre of the cube."),
                                                           number("near", "The distance of the near plane: nothing closer is seen.", 0.1), number("far", "The distance of the far plane: nothing further is seen.", 100) },
                                  { { "direction", PortKind::eValue, "vector", false, "The direction the face looks.", nullptr },
                                    { "up", PortKind::eValue, "vector", false, "The up direction of the face.", nullptr },
                                    { "view", PortKind::eValue, "matrix", false, "The view from the position towards the face.", nullptr },
                                    { "projection", PortKind::eValue, "matrix", false, "The projection matrix: a square 90 degree view, mirrored as cube maps are.", nullptr },
                                    { "viewProjection", PortKind::eValue, "matrix", false, "The projection multiplied by the view. Draw with this one.", nullptr } },
                                  "The camera for one face of a cube map, seen from a point. Draw with its viewProjection into the matching layer of an image, and a "
                                  "shader can sample it as a TextureCube. The picture is mirrored, as cube maps are, so front and back faces are swapped.", nullptr });
                types.back().inputs[1].optional = true;

                Port direction { "direction", PortKind::eValue, "vector", false, "The direction the light shines: the `forward` of the light's entity.", nullptr };
                types.push_back({ "ShadowCascades", "Cameras",
                                  { in("view", "matrix", "The view matrix of the camera the shadows are for."),
                                    in("projection", "matrix", "The projection matrix of the same camera."),
                                    std::move(direction),
                                    in("resolution", "number", "The width of one cascade's shadow map, in pixels. The depth image is twice as wide, for two by two cascades."),
                                    in("distance", "number", "How far from the camera there are shadows: 200 when not given. It never goes past the camera's far plane."),
                                    in("lambda", "number", "How the distance is divided between the cascades: 0 is evenly, 1 makes the near ones much smaller and sharper. 0.85 when not given."),
                                    in("boundsMin", "vector", "The smallest corner of a box round everything that casts a shadow."),
                                    in("boundsMax", "vector", "The largest corner of the box.") },
                                  { { "matrices", PortKind::eValue, "vector", false, "Four matrices, one after another: each goes from the world to one cascade's shadow map.", nullptr },
                                    in("splits", "vector", "How far from the camera each cascade reaches."),
                                    in("worldTexel", "vector", "The size of one shadow map pixel in the world, for each cascade."),
                                    in("tileTexel", "number", "One over the resolution."),
                                    in("direction", "vector", "The direction of the light, with a length of 1.") },
                                  "The matrices for a directional light's shadow maps: four cascades fitted to what a camera sees, the nearest the sharpest. Draw each "
                                  "cascade into a quarter of one depth image.", nullptr });
                Port lights { "lights", PortKind::eValue, "vector", false,
                              "Four numbers for each light: its position and its range. To make the list, Append a ForEach's `worldPosition` and `field.range`, then Collect.", nullptr };
                types.push_back({ "PointShadows", "Cameras",
                                  { std::move(lights),
                                    in("most", "number", "The most lights that can have a shadow map: the first ones do. 8 when not given."),
                                    in("near", "number", "The distance of the near plane: 0.05 when not given. The far plane is the light's range."),
                                    in("each", "number", "How many lights to redraw each frame, taking turns. 0, or not given, redraws all of them. A light that changes is always redrawn at once.") },
                                  { { "matrices", PortKind::eValue, "vector", false, "Six matrices for each light, for +x, -x, +y, -y, +z and -z: each goes from the "
                                        "world to one face. A place with no light has a matrix that sees nothing.", nullptr },
                                    in("count", "number", "How many lights have a map: no more than `most`."),
                                    in("faces", "number", "Six times `most`: the number of matrices, and of layers the shadow image needs."),
                                    in("idle", "vector", "One number for each face: 0 when it is redrawn this frame, 1 when it is left alone. Wire it to the Draw's `idle`.") },
                                  "The matrices for the shadow maps of point lights: six square views for each light, one for each face of a cube. Wire `matrices` to a "
                                  "Draw's `cull` and to the shader.", nullptr });
                Port spots { "lights", PortKind::eValue, "vector", false,
                             "Eight numbers for each light: position, range, direction and outer angle in degrees. To make the list, Append a ForEach's `worldPosition`, "
                             "`field.range`, `forward` and `field.outerAngle`, then Collect.", nullptr };
                types.push_back({ "SpotShadows", "Cameras",
                                  { std::move(spots),
                                    in("most", "number", "The most lights that can have a shadow map: the first ones do. 8 when not given."),
                                    in("near", "number", "The distance of the near plane: 0.05 when not given. The far plane is the light's range."),
                                    in("each", "number", "How many lights to redraw each frame, taking turns. 0, or not given, redraws all of them. A light that changes is always redrawn at once.") },
                                  { { "matrices", PortKind::eValue, "vector", false, "One matrix for each light: it goes from the world to the light's shadow map. A "
                                        "place with no light has a matrix that sees nothing.", nullptr },
                                    in("count", "number", "How many spots have a map: no more than `most`."),
                                    in("maps", "number", "The same as `most`: the number of matrices, and of layers the shadow image needs."),
                                    in("idle", "vector", "One number for each map: 0 when it is redrawn this frame, 1 when it is left alone. Wire it to the Draw's `idle`.") },
                                  "The matrices for the shadow maps of spot lights: one square view for each light, as wide as its cone and as long as its range. Wire "
                                  "`matrices` to a Draw's `cull` and to the shader.", nullptr });
            }
            value("VertexLayout", { hinted({ "attributes", PortKind::eValue, "list", false,
                                      "What a vertex has, in order: { \"semantic\": \"POSITION\", \"type\": \"eFloat\", \"count\": 3 }, and optionally \"binding\", "
                                      "\"instanced\", \"namespace\".", nullptr }, "attributes") },
                  "struct KoralVertexLayout", "The attributes each vertex has, such as POSITION, NORMAL and UV, and their types. Wire it to a pipeline's vertex.layout and a Mesh's vertexLayout.");

            // ---- the screen, and a node by name -------------------------------------------------------------------
            {
                const auto given = [](std::string name, std::string type, std::string doc) {
                    Port port { std::move(name), PortKind::eValue, std::move(type), false, std::move(doc), nullptr };
                    port.optional = true;
                    return port;
                };
                types.push_back({ "Screen", "Resources", {},
                                  { ResourcePort("out", "Image"), given("extent", "vector", "The window's width and height, and 1. Wire it to an image's extent to follow the window."),
                                    given("size", "vector", "The window's width and height."), given("width", "number", "How many pixels across the window is."),
                                    given("height", "number", "The height, in pixels."), given("aspect", "number", "Its width over its height: a lens's `aspect`."),
                                    given("format", "string", "The window's pixel format, usually eBGRA8_SRGB."),
                                    given("scale", "number", "The desktop's scale: 2 on a screen set to 200%. Use it to size a user interface.") },
                                  "The window's picture: what is written here is shown. Blit to it at the end of a frame. It also gives the window's size, aspect and format.", nullptr });
                types.push_back({ "ScreenFramebuffer", "Resources", {},
                                  { ResourcePort("out", "Framebuffer") },
                                  "The window as a framebuffer, with its own depth and stencil. A Draw wired to it draws straight onto the screen, with no Blit needed. "
                                  "For the window's size, use a Screen.", nullptr });
// What a scene's own components hold, as values: read from the world every frame, to be worked on by
                // other nodes and packed into the buffers shaders read.
                const auto out = [&](std::string name, std::string type, std::string doc, const bool shown = false) {
                    Port port { std::move(name), PortKind::eValue, std::move(type), false, std::move(doc), nullptr };
                    port.optional = !shown;
                    return port;
                };
                const auto in = [&](std::string name, std::string type, std::string doc, std::string editor = {}) {
                    Port port { std::move(name), PortKind::eValue, std::move(type), false, std::move(doc), nullptr };
                    port.optional = true;
                    port.editor = std::move(editor);
                    return port;
                };
                types.push_back({ "Selected", "Scene", {},
                                  { out("entityId", "number", "The selected entity's number, or 0 for none. Compare it with a ForEach's `entityId`.", true),
                                    out("present", "number", "1 when an entity is selected, otherwise 0."),
                                    out("picking", "number", "1 in a frame where the scene view was clicked, otherwise 0. The pass that draws the ids for Pick only needs to run then.") },
                                  "The entity selected in the editor, as a number. Use it to draw an outline round the selection.", nullptr });
                {
                    Port of = ResourcePort("buffer", "Buffer", "The GPU buffer with the results, one element for each entity. It is read back one or two frames late.");
                    Port each { "forEach", PortKind::eValue, "string", false, "The id of the ForEach whose entities the results are for, in the same order.", nullptr };
                    Port stride { "stride", PortKind::eValue, "number", false, "The size of one element, in bytes.", nullptr };
                    Port position { "position", PortKind::eValue, "number", false, "The byte of an element where its position starts: three floats, relative to the entity's parent.", nullptr };
                    Port rotation { "rotation", PortKind::eValue, "number", false, "The byte of an element where its rotation starts: a quaternion of four floats, x y z w.", nullptr };
                    Port fields { "fields", PortKind::eValue, "struct", false, "Other fields to write, as `Component.field`, each with the byte of an element it starts "
                                        "at: { \"Spin.velocity\": 32 }.", nullptr };
                    Port idle { "idle", PortKind::eValue, "number", false, "When not zero, or true, nothing is written back.", nullptr };
                    Port follows { "follows", PortKind::eValue, "number", false, "The byte of an element with a float that marks entities not to write back. Where it is "
                                        "not 0, the entity moves the body instead, as a script does with a kinematic body.", nullptr };
                    Port velocity { "velocity", PortKind::eValue, "number", false, "The byte of an element where its velocity starts: three floats. When given, positions "
                                        "are moved forward to make up for being read back late.", nullptr };
                    Port spin { "spin", PortKind::eValue, "number", false, "The byte of an element where its angular velocity starts: three floats, in radians a second. "
                                        "When given, rotations are turned forward to make up for being read back late.", nullptr };
                    position.optional = rotation.optional = fields.optional = idle.optional = follows.optional = velocity.optional = spin.optional = true;
                    types.push_back({ "WriteBack", "Scene", { std::move(of), std::move(each), std::move(stride), std::move(position), std::move(rotation), std::move(fields), std::move(idle), std::move(follows),
                                                              std::move(velocity), std::move(spin) }, {},
                                      "Copies results from a GPU buffer back into the entities they belong to: positions, rotations and component fields. Use it for a "
                                      "simulation that runs in a compute shader. If something else moves one of the entities, such as a script or the gizmo, the setup "
                                      "passes run again from the new positions.", nullptr });
                }
                types.push_back({ "Time", "Scene", {},
                                  { out("seconds", "number", "Seconds since the graph started. It keeps going even when the scene is not playing.", true),
                                    out("dt", "number", "How long the last frame took, in seconds, and never more than 0.25."),
                                    out("frame", "number", "The number of this frame, counting from 0.") },
                                  "How long the graph has been running, how long the last frame took, and the frame's number. For a pass on a fixed page, use FixedStep.", nullptr });
                types.push_back({ "FixedStep", "Scene", {},
                                  { out("dt", "number", "The length of one fixed step, in seconds.", true),
                                    out("steps", "number", "How many fixed steps are taken in this frame. It can be 0."),
                                    out("count", "number", "How many fixed steps have been taken in total."),
                                    out("lost", "number", "How many steps were skipped because frames took too long. The limit for one frame is the graph's fixedStepsAtMost."),
                                    out("alpha", "number", "How far this frame is between the last step and the next, 0 to 1. Blend the last two states by it for smooth motion.") },
                                  "The length and number of the fixed steps a simulation runs at. Steps are only taken while the scene plays.", nullptr });

                // Every entity that has a component, one after another, and a buffer a shader declares with an element
                // for each: the fields of the one wired to the fields of the other.
                {
                    Port component = hinted({ "component", PortKind::eValue, "string", false, "The component the entities have. Its fields are outputs, `field.<name>`.", nullptr }, "component");
                    component.optional = true;
                    Port with = hinted({ "with", PortKind::eValue, "list", false, "Other components an entity must have too. Their fields are outputs, "
                                        "`<Component>.<field>`.", nullptr }, "components");
                    Port without = hinted({ "without", PortKind::eValue, "list", false, "Components an entity must not have.", nullptr }, "components");
                    with.optional = without.optional = true;
                    Port where { "where", PortKind::eValue, "struct", false, "Keep only entities whose fields have certain values, such as { \"field.kind\": 2 }. Each is "
                                        "a number, or true or false.", nullptr };
                    where.optional = true;
                    Port repeat { "repeat", PortKind::eValue, "number", false, "How many elements to make for each entity: 6 for the faces of a point light, for example. 1 when not given.", nullptr };
                    repeat.optional = true;
                    repeat.initial = Value(1);
                    Port tests = hinted({ "conditions", PortKind::eValue, "list", false, "Tests an entity must pass, by name. Each has its own inputs, "
                                        "`<condition>.<input>`. HasAttributes keeps meshes with certain vertex attributes, and a script's Conditions class can add more.", nullptr }, "conditions");
                    tests.optional = true;
                    Port named = hinted({ "entity", PortKind::eValue, "string", false, "The entity's name. When not given, it is the first with the component.", nullptr }, "entity");
                    named.optional = true;
                    std::vector<Port> each {
                        out("index", "number", "The position of this element, counting from 0."), out("count", "number", "How many elements there are: the number of entities times `repeat`."),
                        out("turn", "number", "Which of the entity's `repeat` elements this is, counting from 0."),
                        out("entityIndex", "number", "The position of this entity among them, counting from 0."), out("entities", "number", "How many entities there are."),
                        out("entityId", "number", "The entity's number, counting from 1. Draw it into an image for Pick to read."),
                        out("matrix", "matrix", "The entity's transform in the world, with its parents' included. Wire it to a Draw's `push.model`."),
                        out("normalMatrix", "matrix", "The matrix to transform normals with: the inverse of `matrix`, transposed."),
                        out("previousMatrix", "matrix", "The entity's matrix in the previous frame, for motion vectors."),
                        out("worldPosition", "vector", "The entity's position in the world."), out("forward", "vector", "The direction the entity faces, in the world."),
                        out("up", "vector", "The entity's up direction, in the world."), out("right", "vector", "The entity's right direction, in the world."),
                        out("position", "vector", "The entity's position, relative to its parent."), out("rotation", "vector", "The entity's rotation in degrees, relative to its parent."),
                                    out("orientation", "vector", "The entity's rotation as a quaternion (x, y, z, w), relative to its parent."),
                        out("scale", "vector", {}),
                        out("present", "number", "1 when there is at least one entity, otherwise 0."),
                        out("element", "bundle", "The component fields and the transform, as one Bundle. Wire it to a buffer's `fields` to fill each field with the same name.") };
                    // On the node: where it is, as one Bundle — and, as the graph runs, each of its components' fields as one,
                    // by the component's name. The rest are there to wire, and put on the node by asking; what a Bundle holds is
                    // shown by taking it apart (Unbundle), and grouped as it where the editor lists what a node gives.
                    for (auto& port : each)
                        if (IsPlacementOutput(port.name)) {
                            port.group = "transform";
                            port.shown = IsShownPlacement(port.name);     // taken apart: on the node, the rest asked for
                        }
                    each.insert(each.begin(), out("transform", "bundle", "The entity's whole transform as one Bundle: matrix, normalMatrix, previousMatrix, "
                                        "worldPosition, forward, up, right, position, rotation, orientation and scale.", true));
                    // Each one's element of a buffer a shader marks [entity("PER_INSTANCE")], filled from what they have: wired to
                    // a Draw's (a TraceRays', a Dispatch's) buffer of it, it says whose entities are drawn — the loop's.
                    Port instances = ResourcePort("instances", "Instances", "Fills a Draw's buffer of instances, the one the shader marks [entity(\"PER_INSTANCE\")], "
                                        "with one element for each entity. Transforms, ids and materials are filled in, and other fields come from component fields of the same name.");
                    std::vector<Port> looped = each;
                    looped.insert(looped.begin() + 1, instances);
                    types.push_back({ "ForEach", "Scene", { component, with, without, where, tests, repeat }, looped,
                                      "Goes through every entity that has a component, giving its fields and its transform. Whatever is wired from it is worked out once "
                                      "for each entity: a Draw draws each one, and a BufferBuilder gets an element for each.", nullptr });
                    // One entity, not a loop: the first with a component, or the one named — its fields, and where it is.
                    std::vector<Port> one;
                    for (const auto& port : each)
                        if (port.name != "index" && port.name != "count" && port.name != "turn" && port.name != "entityIndex" && port.name != "entities") one.push_back(port);
                    one.back().doc = "1 when the entity was found, otherwise 0.";
                    Port first = component;
                    first.doc = "The component to look for. When not given, `entity` says which entity it is.";
                    first.optional = true;
                    types.push_back({ "Entity", "Scene", { std::move(first), with, named }, one,
                                      "A single entity, such as the camera or the sun: the first one that has a component, or the one you name. It gives the component's "
                                      "fields and the entity's transform.", nullptr });
                    // Every entity, and those of them a filter keeps: a ForEach in steps, each wired to the next.
                    std::vector<Port> every = looped;
                    every.insert(every.begin(), out("out", "entities", "The entities, for a Filter or a SceneBounds.", true));
                    every.erase(std::ranges::find(every, "turn", &Port::name));
                    types.push_back({ "Entities", "Scene", {}, every,
                                      "Goes through every entity in the world, giving its transform. Follow it with a Filter to keep only those with certain components. "
                                      "Whatever is wired from it is worked out once for each entity.", nullptr });
                    Port of { "entities", PortKind::eValue, "entities", false, "The entities to choose from: an Entities node or another Filter.", nullptr };
                    Port keep = with, drop = without;
                    keep.doc = "The components an entity must have. Their fields are outputs, such as `Mesh.mesh`.";
                    drop.doc = "Components an entity must not have.";
                    Port groupBy = hinted({ "groupBy", PortKind::eValue, "string", false, "A component to group by. Entities whose component is the same, such as the "
                                        "same mesh, are put next to each other.", nullptr }, "component");
                    groupBy.optional = true;
                    Port only { "entityId", PortKind::eValue, "number", false, "Keep only the entity with this number, such as a Selected node's `entityId`. 0 keeps "
                                        "none. When not given, all are kept.", nullptr };
                    only.optional = true;
                    std::vector<Port> kept = every;
                    kept.push_back(out("group", "number", "Which group this entity is in, counting from 0. 0 without `groupBy`."));
                    kept.push_back(out("groups", "list", "Where each group starts and how many entities it has. Wire it to an IndirectDraws."));
                    kept.push_back(out("groupCount", "number", "How many groups there are."));
                    types.push_back({ "Filter", "Scene", { std::move(of), std::move(keep), std::move(drop), where, tests, std::move(groupBy), std::move(only) }, kept,
                                      "Keeps only the entities that have every component in `with` and none in `without`. It gives their fields and transforms, one "
                                      "entity at a time, so a Draw wired from it draws each one. Use `groupBy` to put entities with the same mesh next to each other.", nullptr });

                    Port module { "module", PortKind::eValue, "string", false, "The shader module that declares the buffer: a .slang file among the project's shaders, by "
                                        "its name without the ending.", nullptr };
                    module.editor = "module";
                    Port entry { "entry", PortKind::eValue, "string", false, "An entry point of the module that uses the buffer.", nullptr };
                    entry.editor = "entry";
                    Port parameter { "parameter", PortKind::eValue, "string", false, "The buffer's name in the shader: `lights` for `StructuredBuffer<Light> lights`.", nullptr };
                    Port after = ResourcePort("after", "Buffer", "Another buffer with the same layout whose elements go first, to put several kinds of entity in one buffer.");
                    after.optional = true;
                    Port fields { "fields", PortKind::eValue, "bundle", false, "A Bundle that fills every field with the same name, such as a ForEach's `element`. A "
                                        "field wired on its own takes its own wire.", nullptr };
                    fields.optional = true;
                    types.push_back({ "ShaderBuffer", "Resources", { std::move(module), std::move(entry), std::move(parameter), std::move(after), fields },
                                      { ResourcePort("out", "Buffer"), out("count", "number", "How many elements the buffer holds."),
                                        out("stride", "number", "The size of one element, in bytes.") },
                                      "A buffer laid out to match one that a shader declares, with an input for each field of its struct. Wire the fields from a ForEach "
                                      "to get an element for each entity; otherwise it holds a single element.", nullptr });

                    // A buffer of a component, laid out as it is: a ForEach of it and a BufferBuilder of its fields, as one node.
                    Port whose = component;
                    whose.doc = "The component whose entities go in the buffer.";
                    Port ticked = hinted({ "fields", PortKind::eValue, "list", false, "Which fields to include: the component's, and any of worldPosition, forward, up, "
                                        "right, position, rotation, scale, orientation, matrix, normalMatrix, previousMatrix and entityId. The component's always come "
                                        "first, then the rest in this order. When not given: all of the component's, worldPosition, forward and matrix.", nullptr }, "componentFields");
                    ticked.optional = true;
                    Port laidOut { "usage", PortKind::eValue, "string", false, "How the shader reads it. eStorage is a StructuredBuffer (std430 layout), eUniform a "
                                        "ConstantBuffer (std140 layout).", nullptr };
                    laidOut.optional = true;
                    laidOut.choices = { "eStorage", "eUniform" };
                    laidOut.initial = Value("eStorage");
                    Port most { "count", PortKind::eValue, "number", false, "The most elements the buffer holds. When not given, there is one for each entity.", nullptr };
                    most.optional = true;
                    Port before = ResourcePort("after", "Buffer", "Another buffer with the same layout whose elements go first, to put several kinds of entity in one buffer.");
                    before.optional = true;
                    types.push_back({ "ComponentBuffer", "Resources", { std::move(whose), std::move(ticked), with, without, where, std::move(laidOut), std::move(most), std::move(before) },
                                      { ResourcePort("out", "Buffer"), out("count", "number", "How many elements the buffer holds.", true),
                                        out("stride", "number", "The size of one element, in bytes."), out("bytes", "number", "The size of the whole buffer, in bytes.") },
                                      "A buffer with an element for each entity that has a component, holding the fields you choose. Wire `field.<name>` to replace one "
                                      "field with a value of your own.", nullptr });
                }


                // A buffer whose element is laid out on the node: its fields, by name and type, and as many elements as it is told.
                {
                    Port layout = hinted({ "layout", PortKind::eValue, "list", false,
                                           "The fields of one element, in order, each with a name and a type. They are laid out like a shader struct with the same fields.", nullptr }, "fields");
                    Port count { "count", PortKind::eValue, "number", false,
                                 "How many elements the buffer holds. When not given, there is one for each element of the loop its fields come from, or a single one.", nullptr };
                    count.optional = true;
                    Port rules { "usage", PortKind::eValue, "string", false,
                                 "How the shader reads it. eStorage is a StructuredBuffer (std430 layout), eUniform a ConstantBuffer (std140 layout).", nullptr };
                    rules.optional = true;
                    rules.choices = { "eStorage", "eUniform" };
                    rules.initial = Value("eStorage");
                    Port after = ResourcePort("after", "Buffer", "Another buffer with the same layout whose elements go first, to put several kinds of entity in one buffer.");
                    after.optional = true;
                    Port fields { "fields", PortKind::eValue, "bundle", false, "A Bundle that fills every field with the same name, such as a ForEach's `element`. A "
                                        "field wired on its own takes its own wire.", nullptr };
                    fields.optional = true;
                    types.push_back({ "BufferBuilder", "Resources", { std::move(layout), std::move(count), std::move(rules), std::move(after), std::move(fields) },
                                      { ResourcePort("out", "Buffer"), out("count", "number", "How many elements the buffer holds.", true),
                                        out("stride", "number", "The size of one element, in bytes."), out("bytes", "number", "The size of the whole buffer, in bytes.") },
                                      "A buffer whose elements you lay out here, with an input for each field. Wire the fields from a ForEach or a Grid to get an element "
                                      "for each; otherwise it holds a single element.", nullptr });
                }
                        }
            {
                // An image sized by the window, or by another image: the Screen, the scale and the rounding written out for it.
                Port format { "format", PortKind::eValue, "string", false, "What each pixel holds, such as eRGBA16_SFLOAT for light or eD32_SFLOAT for depth.", nullptr };
                format.editor = "format";
                format.initial = Value("eRGBA16_SFLOAT");
                Port scale { "scale", PortKind::eValue, "value", false, "The size relative to the window or to `sizeOf`: 0.5 is half as wide and half as high. A vector "
                                        "scales each way separately.", nullptr };
                scale.optional = true;
                scale.initial = Value(1);
                Port sizeOf = ResourcePort("sizeOf", "Image", "The image to take the size from: the window when not wired.");
                sizeOf.optional = true;
                Port extent { "extent", PortKind::eValue, "vector", false, "A fixed size in pixels, instead of following something.", nullptr };
                extent.optional = true;
                Port mips = Number("mipLevels", "How many mip levels: 1 when not given. 0 makes all of them, down to one pixel.");
                mips.optional = true;
                Port layers = Number("arrayLayers", "How many layers: 1 when not given.");
                layers.optional = true;
                Port transient { "transient", PortKind::eValue, "bool", false,
                                 "Save memory by sharing it with other transient resources that are not needed at the same time. What it holds is lost at the end of the frame.", nullptr };
                transient.optional = true;
                types.push_back({ "RenderTarget", "Resources", { std::move(format), std::move(scale), std::move(sizeOf), std::move(extent), std::move(mips), std::move(layers), std::move(transient) },
                                  { ResourcePort("out", "Image"), { "extent", PortKind::eValue, "vector", false, "The width, the height and 1.", nullptr } },
                                  "An image to draw into whose size follows the window, or another image, times a scale. It is made again when that size changes. How it "
                                  "may be used is worked out from what it is wired to.", nullptr });
            }
            types.push_back({ "MeshBuffers", "Resources", { ResourcePort("mesh", "Mesh", "The mesh, from a Primitive or an entity's Mesh component for example.") },
                              { ResourcePort("vertices", "Buffer", "The buffer that holds the positions."),
                                ResourcePort("indices", "Buffer", "The index buffer, 32 bits for each index. Empty for a mesh without indices."),
                                Number("stride", "The size of one vertex in that buffer, in bytes."), Number("position", "The byte of a vertex where its position starts: three floats."),
                                Number("vertexCount"), Number("indexCount"),
                                Number("firstIndex", "The mesh's first index. The meshes of a model share one buffer."),
                                Number("vertexOffset", "The number to add to each index. The meshes of a model share one buffer."),
                                ResourcePort("normals", "Buffer", "The buffer that holds the normals, if the mesh has them."), Number("normalsStride"), Number("normalsOffset"),
                                ResourcePort("uvs", "Buffer", "The buffer that holds the first UVs, if the mesh has them."), Number("uvsStride"), Number("uvsOffset") },
                              "The vertex and index buffers of a mesh, for a compute shader to read. Use it for a mesh collider, or to scatter things over a surface.", nullptr });
            types.push_back({ "Primitive", "Resources",
                              { chosen({ "shape", PortKind::eValue, "string", false,
                                         "The shape: each is about one unit across and centred on the origin. ePlane faces up and eQuad faces +z. eGrid is a plane of 64 "
                                        "by 64 squares, eIcosphere a sphere with even triangles, and eInsideCube and eInsideSphere face inwards, for a sky.", nullptr },
                                       [] {
                                           std::vector<std::string> shapes;
                                           for (const auto& name : DefaultMeshNames()) shapes.push_back("e" + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])))) + name.substr(1));
                                           return shapes;
                                       }()) },
                              { ResourcePort("out", "Mesh"), { "layout", PortKind::eValue, "struct KoralVertexLayout", false, "Its vertex layout: POSITION, NORMAL, "
                                        "tangents if the graph asks for them, and UV. Wire it to the pipeline's vertex.layout.", nullptr } },
                              "A ready-made mesh of a simple shape, such as a cube, a sphere or a plane, with positions, normals and texture coordinates.", nullptr });
            // ---- many meshes drawn as one: packed, and drawn by the commands a buffer holds ------------------------------
            {
                Port meshes = ResourcePort("meshes", "Mesh", "The meshes to join: a Filter's `Mesh.mesh`, usually with `groupBy` set to Mesh. Each different mesh is packed once.");
                Port positions { "positions", PortKind::eValue, "bool", false, "Pack only the positions, three floats each. This suits a compute shader that reads "
                                        "triangles, and the meshes can have different layouts.", nullptr };
                Port attributes { "attributes", PortKind::eValue, "list", false, "Pack only these attributes, such as \"POSITION\", \"NORMAL\" and \"UV\", so meshes with "
                                        "different layouts can be joined. A mesh without one of them gets zeros.", nullptr };
                attributes.optional = true;
                types.push_back({ "MeshPack", "Resources", { std::move(meshes), std::move(positions), std::move(attributes) },
                                  { ResourcePort("mesh", "Mesh", "The joined mesh, for an indirect Draw."),
                                    { "layout", PortKind::eValue, "struct KoralVertexLayout", false, "Its vertex layout. Wire it to the pipeline's vertex.layout.", nullptr },
                                    { "ranges", PortKind::eValue, "list", false, "Which part of the joined mesh each mesh is, with its bounds. Wire it to an IndirectDraws.", nullptr },
                                    ResourcePort("rangeBuffer", "Buffer", "The same as a buffer for shaders. 48 bytes for each mesh: uint firstIndex, indexCount; int "
                                        "vertexOffset; uint unused; float4 boundsMin, boundsMax."),
                                    { "count", PortKind::eValue, "number", false, "How many meshes it holds.", nullptr } },
                                  "Many meshes joined into one, so they can all be drawn together. Wire it to IndirectDraws to draw many different meshes with one Draw. "
                                  "The meshes must share a vertex layout, unless only some attributes are packed.", nullptr });
                // ---- the same meshes cut into meshlets, for task and mesh shaders ----------------------------------------
                {
                    Port packed = ResourcePort("mesh", "Mesh", "The joined mesh: a MeshPack's `mesh`.");
                    Port packedRanges { "ranges", PortKind::eValue, "list", false, "The MeshPack's `ranges`.", nullptr };
                    Port mostVertices { "maxVertices", PortKind::eValue, "number", false, "The most vertices in one meshlet. It must not be more than the mesh shader can output.", nullptr };
                    mostVertices.optional = true;
                    mostVertices.initial = Value(64);
                    Port mostTriangles { "maxTriangles", PortKind::eValue, "number", false, "The most triangles in one meshlet.", nullptr };
                    mostTriangles.optional = true;
                    mostTriangles.initial = Value(124);
                    types.push_back({ "Meshlets", "Resources", { std::move(packed), std::move(packedRanges), std::move(mostVertices), std::move(mostTriangles) },
                                      { ResourcePort("meshlets", "Buffer", "48 bytes for each meshlet: uint vertexOffset, vertexCount, triangleOffset, triangleCount; "
                                        "float4 sphere (centre and radius); float4 cone (the direction it faces, and the cosine beyond which it all faces away)."),
                                        ResourcePort("vertices", "Buffer", "A uint for each vertex of each meshlet: its number in the joined mesh."),
                                        ResourcePort("triangles", "Buffer", "A uint for each triangle of each meshlet: its three corners, one byte each, as numbers within the meshlet."),
                                        ResourcePort("meshRanges", "Buffer", "16 bytes for each mesh, in the pack's order: uint firstMeshlet, uint meshletCount and two unused."),
                                        { "count", PortKind::eValue, "number", false, "How many meshlets there are.", nullptr },
                                        { "most", PortKind::eValue, "number", false, "The number of meshlets in the mesh that has the most.", nullptr } },
                                      "The meshes of a MeshPack split into small clusters of triangles, each with bounds to cull it by. They are for mesh shaders: a task "
                                      "shader skips the clusters out of sight, and a mesh shader draws the rest.", nullptr });
                }
                // ---- the same entities as a scene rays are traced through ----------------------------------------------
                {
                    Port each = ResourcePort("meshes", "Mesh", "The entities' meshes: the same Filter's `Mesh.mesh` the MeshPack takes. The instances are in the Filter's order.");
                    Port packed = ResourcePort("mesh", "Mesh", "The joined mesh: the MeshPack's `mesh`.");
                    Port packedRanges { "ranges", PortKind::eValue, "list", false, "The MeshPack's `ranges`.", nullptr };
                    Port masked { "masked", PortKind::eValue, "string", false, "A component that marks entities with holes cut by a texture's alpha, such as leaves. Rays "
                                        "run an any-hit shader for them; everything else is solid.", nullptr };
                    masked.optional = true;
                    Port unshadowing { "noShadow", PortKind::eValue, "string", false, "A component that marks entities that cast no shadow, such as a lamp's bulb. Their "
                                        "instance mask is 2 and every other's is 3, so rays traced with a mask of 1 pass through them.", nullptr };
                    unshadowing.optional = true;
                    types.push_back({ "RayScene", "Resources", { std::move(each), std::move(packed), std::move(packedRanges), std::move(masked), std::move(unshadowing) },
                                      { ResourcePort("structure", "AccelerationStructure", "The top-level acceleration structure. It is made again when an entity moves, "
                                        "and so is what is wired to it. To avoid that, read it through `scene`."),
                                        ResourcePort("scene", "Buffer", "A 16-byte buffer for shaders: the structure's bindless index, the number of instances and two "
                                        "unused. The index is ~0u when there is nothing to trace, so check it first."),
                                        ResourcePort("meshOf", "Buffer", "A uint for each instance, read with InstanceID(): which mesh of the pack it uses."),
                                        { "count", PortKind::eValue, "number", false, "How many instances there are.", nullptr } },
                                      "The entities of a Filter as a scene for ray tracing. Each mesh is stored once and placed wherever an entity uses it. It is updated "
                                      "when entities move, appear or disappear. InstanceID() in a shader is the entity's position in the Filter.", nullptr });
                }
                Port ranges { "ranges", PortKind::eValue, "list", false, "The MeshPack's `ranges`.", nullptr };
                Port groups { "groups", PortKind::eValue, "list", false, "How many entities use each mesh: the `groups` of a Filter with `groupBy` set to Mesh.", nullptr };
                Port mode { "mode", PortKind::eValue, "string", false, "eCPU draws every entity. eGPU starts each frame with none, for a compute pass to add the visible ones.", nullptr };
                mode.optional = true;
                mode.choices = { "eCPU", "eGPU" };
                mode.initial = Value("eCPU");
                types.push_back({ "IndirectDraws", "Resources", { std::move(ranges), std::move(groups), std::move(mode) },
                                  { ResourcePort("commands", "Buffer", "A VkDrawIndexedIndirectCommand for each mesh, 20 bytes each: indexCount, instanceCount, "
                                        "firstIndex, vertexOffset, firstInstance. A Draw's `indirect`."),
                                    { "drawCount", PortKind::eValue, "number", false, "How many commands there are. Wire it to the Draw's `drawCount`.", nullptr },
                                    { "stride", PortKind::eValue, "number", false, "The size of one command, in bytes: 20. Wire it to the Draw's `stride`.", nullptr },
                                    ResourcePort("visible", "Buffer", "For eGPU: a buffer where the compute pass writes the number of each visible instance. Each "
                                        "command's start at its firstInstance.") },
                                  "The buffer of draw commands an indirect Draw reads: one command for each mesh of a MeshPack, drawing all the entities that use it. In "
                                  "the shader, the instance is SV_StartInstanceLocation + SV_InstanceID.", nullptr });
            }
            // ---- functions: many nodes as one, called wherever they are wanted ------------------------------------------
            {
                Port function = hinted({ "function", PortKind::eValue, "string", false, "The name of the function to call.", nullptr }, "function");
                types.push_back({ "Function", "Functions", { std::move(function) }, {},
                                  "A call to a function of the project: a group of nodes used as one. Its inputs and outputs are those of the function, and its passes "
                                  "run where the call is. Double-click it to open the function; a change there applies to every call.", nullptr });
                const auto edge = [&](const char* doc) {
                    Port name { "name", PortKind::eValue, "string", false, doc, nullptr };
                    return name;
                };
                Port kind { "kind", PortKind::eValue, "string", false, "What kind of thing it carries. A specific kind, such as eNumber, eMatrix, eImage or eFramebuffer, "
                                        "only accepts matching wires. eValue takes any value, eResource any resource and eEntities the entities of a Filter.", nullptr };
                kind.choices = { "eValue", "eNumber", "eBool", "eVector", "eMatrix", "eText", "eList", "eEntities", "eMesh", "eBuffer", "eImage", "eImageView", "eFramebuffer", "eSampler", "eResource" };
                kind.initial = Value("eValue");
                Port initial { "default", PortKind::eValue, "value", false, "The value used when a call leaves this input empty.", nullptr };
                initial.optional = true;
                Port order { "order", PortKind::eValue, "number", false, "Its position on the call, counting from 0. Without one, it follows the order on the page, top to bottom.", nullptr };
                order.optional = true;
                Port given { "value", PortKind::eValue, "value", false, "What the call gives it, while the function is open.", nullptr };
                given.optional = true;
                types.push_back({ "FunctionInput", "Functions", { edge("The name this input has on every call."), kind, std::move(initial), given, order },
                                  { { "out", PortKind::eValue, "value", false, "What the call was given.", nullptr } },
                                  "An input of the function being edited. It becomes an input of every call, and gives the function's nodes what the call was given.", nullptr });
                Port wired = given;
                wired.optional = false;
                wired.doc = "What to give the caller.";
                types.push_back({ "FunctionOutput", "Functions", { edge("The name this output has on every call."), kind, wired, order },
                                  { { "out", PortKind::eValue, "value", false, "The same value, for what is wired to it while the function is open.", nullptr } },
                                  "An output of the function being edited. What is wired to it becomes an output of every call.", nullptr });
            }
            // ---- what is done more than once, and one of several ways -------------------------------------------------
            {
                const auto given = [](std::string name, std::string type, std::string doc) {
                    Port port { std::move(name), PortKind::eValue, std::move(type), false, std::move(doc), nullptr };
                    port.optional = true;
                    return port;
                };
                Port count { "count", PortKind::eValue, "number", false, "How many turns: a whole number, given here.", nullptr };
                count.initial = Value(4);
                types.push_back({ "Repeat", "Flow", { std::move(count) },
                                  { { "index", PortKind::eValue, "number", false, "The number of this turn, counting from 0.", nullptr },
                                    given("reverse", "number", "The number of this turn counted backwards: count - 1 on the first, 0 on the last."),
                                    given("count", "number", "How many turns there are."),
                                    given("first", "bool", "True on the first turn."), given("last", "bool", "True on the last turn.") },
                                  "A loop over nodes: whatever is wired from it is made once for each turn. Use it for a view of each mip level, or a pass for each "
                                  "layer. Give it a number of turns, or wire a list to `over` to have a turn for each thing in it. For many values rather than many "
                                  "nodes, use ForEachItem or Grid.", nullptr });
                {
                    Port& turns = types.back().inputs.front();
                    turns.doc = "How many turns to make: up to 4096. Ignored when `over` is wired.";
                    const auto listed = [](std::string name, std::string doc) {
                        Port port { std::move(name), PortKind::eResource, "Anything", false, std::move(doc), nullptr };
                        port.optional = true;
                        return port;
                    };
                    types.back().inputs.push_back(listed("over", "A list to loop over, with one turn for each item: up to 4096."));
                    types.back().inputs.push_back(given("inside", "value", "Wire any output of another loop here to put this loop inside it."));
                    types.back().outputs.insert(types.back().outputs.begin() + 1, listed("item", "This turn's item from the `over` list."));
                    // Several lists at once, a thing of each a turn.
                    std::vector<Port> lists, things;
                    for (const char* name : { "a", "b", "c", "d" }) {
                        lists.push_back(listed(name, "A list of values, resources or other lists."));
                        things.push_back(listed(name, std::format("The thing of `{}` that is this turn's.", name)));
                        lists.back().optional = things.back().optional = name[0] > 'b';
                    }
                    lists.push_back(given("inside", "value", "Wire any output of another loop here to put this loop inside it."));
                    things.push_back({ "index", PortKind::eValue, "number", false, "The number of this turn, counting from 0.", nullptr });
                    for (auto& more : { given("reverse", "number", "The number of this turn counted backwards: count - 1 on the first, 0 on the last."), given("count", "number", "How many turns there are: the length of the shortest list."),
                                        given("first", "bool", "True on the first turn."), given("last", "bool", "True on the last turn.") }) things.push_back(more);
                    types.push_back({ "Zip", "Flow", std::move(lists), std::move(things),
                                      "A loop over several lists together. Turn i gives item i of each list: for example, each camera with the layer it is drawn into. It "
                                      "stops at the end of the shortest list, and whatever is wired from it is made once for each turn.", nullptr });
                    const auto list = [](std::string doc) { return Port { "list", PortKind::eResource, "Anything", false, std::move(doc), nullptr }; };
                    const auto many = [&](std::string doc) { return Port { "out", PortKind::eResource, "Anything", false, std::move(doc), nullptr }; };
                    types.push_back({ "ForEachItem", "Flow", { list("The list to go through. It must hold values, not resources."),
                                        given("inside", "value", "Wire any output of another loop here to put this loop inside it. Not needed when the list itself comes from that loop.") },
                                      { { "item", PortKind::eValue, "value", false, "The current item.", nullptr },
                                        { "index", PortKind::eValue, "number", false, "The position of the item, counting from 0.", nullptr }, given("count", "number", "How many there are.") },
                                      "Goes through a list of values one at a time. Whatever is wired from it is worked out once for each item, and a BufferBuilder gets "
                                      "an element for each. It makes no new nodes, so the list can be long. To have a pass or a view for each item, use a Repeat.", nullptr });
                    Port of { "of", PortKind::eValue, "string", false, "What kind of items the list has. Numbers and vectors can be typed on the node.", nullptr };
                    of.choices = { "Anything", "Float", "Int", "Bool", "Vec2", "Vec3", "Vec4" };
                    of.initial = Value("Anything");
                    of.optional = true;
                    of.place = Placement::eNode;
                    types.push_back({ "List", "Flow", { std::move(of), { "item[]", PortKind::eResource, "Anything", true, "An item of the list: a value, a resource or another list.", nullptr } },
                                      { many("The list."), given("count", "number", "How many items the list has.") },
                                      "Makes a list from the things wired to it or typed on it, in order.", nullptr });
                    types.push_back({ "Item", "Flow", { list("The list."), given("index", "number", "The position of the item, counting from 0. The last one when not given."),
                                                        { "otherwise", PortKind::eResource, "Anything", false, "What to give when the list has no such item. When not "
                                        "given and the list is empty, whatever is wired from it waits.", nullptr } },
                                      { many("The item.") }, "One item of a list, by its position.", nullptr });
                    types.back().inputs.back().optional = true;
                    Port size { "size", PortKind::eValue, "number", false, "How many items go in each group.", nullptr };
                    size.initial = Value(6);
                    types.push_back({ "Group", "Flow", { list("The list."), std::move(size) },
                                      { many("The groups: a list of lists."), { "count", PortKind::eValue, "number", false, "How many groups there are.", nullptr } },
                                      "Splits a list into groups of a fixed size. For example, the cameras of all the lights, six at a time. The last group is smaller "
                                      "when the list does not divide evenly.", nullptr });
                    types.push_back({ "Flatten", "Flow", { list("A list of lists.") },
                                      { many("All the items, in one list."), { "count", PortKind::eValue, "number", false, "How many there are.", nullptr } },
                                      "Joins a list of lists into a single list. For example, the six cameras of each light become one list of every camera.", nullptr });
                }
                // A loop of values alone: no node a turn, as a Repeat's, and no entity an element, as a ForEach's.
                Port across { "countX", PortKind::eValue, "number", false, "How many points along x.", nullptr };
                Port up { "countY", PortKind::eValue, "number", false, "How many points along y. Leave it at 1 for a grid on the ground.", nullptr };
                Port along { "countZ", PortKind::eValue, "number", false, "How many points along z. Leave it at 1 for a line or an upright grid.", nullptr };
                across.initial = Value(10);
                up.initial = along.initial = Value(1);
                Port around { "inside", PortKind::eValue, "value", false, "Wire any output of another loop here to put this loop inside it.", nullptr };
                around.optional = true;
                types.push_back({ "Grid", "Flow", { std::move(across), std::move(up), std::move(along), std::move(around) },
                                  { { "index", PortKind::eValue, "number", false, "The number of this point, counting from 0: x + countX * (y + countY * z).", nullptr },
                                    { "x", PortKind::eValue, "number", false, "The position along x, counting from 0.", nullptr },
                                    { "y", PortKind::eValue, "number", false, "The position along y, counting from 0.", nullptr },
                                    { "z", PortKind::eValue, "number", false, "The position along z, counting from 0.", nullptr },
                                    given("count", "number", "How many points there are: countX * countY * countZ.") },
                                  "Goes through the points of a 1D, 2D or 3D grid, giving the index and the x, y and z of each. Whatever is wired from it is worked out "
                                  "once for each point, so a BufferBuilder can fill a buffer of instances to draw. It runs on the CPU, and only again when an input "
                                  "changes; for hundreds of thousands of points, use the Instances function, which runs on the GPU.", nullptr });
                types.push_back({ "ScriptFunction", "Flow", { hinted({ "function", PortKind::eValue, "string", false,
                                      "The function to call, as <Class>.<function>. It must be marked [GraphFunction], in a class that extends GraphFunctions.", nullptr }, "scriptFunction") },
                                  { given("out", "value", "What the function returned."),
                                    given("count", "number", "How many items it returned, when it returns a list.") },
                                  "Calls a function written in one of the project's scripts, for what is easier to write as code than as nodes. The function's arguments "
                                  "are the inputs, and what it returns is `out`. Wired from a ForEach or a Grid it is called once for each element, and only again when an input changes.", nullptr });
                Port of = hinted({ "of", PortKind::eValue, "string", false, "The id of a node in a loop.", nullptr }, "node");
                Port first = hinted({ "first", PortKind::eValue, "string", false, "The id of the node to use on the first turn.", nullptr }, "node");
                first.optional = true;
                types.push_back({ "Previous", "Flow", { of, std::move(first) }, { ResourcePort("out", "Anything") },
                                  "What a node in a loop made on the previous turn. Use it when each turn continues from the last, such as each level of a mip chain. On "
                                  "the first turn, it gives the node named by `first`.", nullptr });
                Port output { "output", PortKind::eValue, "string", false, "For a function call: which of its outputs. The first when not given.", nullptr };
                output.optional = true;
                types.push_back({ "Element", "Flow", { of, given("index", "number", "Which turn, counting from 0. The last one when not given."), std::move(output) }, { ResourcePort("out", "Anything") },
                                  "What a node in a loop made on one particular turn. Use it outside the loop, for example to take the last mip level. It also takes one "
                                  "output of a function call.", nullptr });
                Port text { "text", PortKind::eValue, "string", false, "The text of the note.", nullptr };
                text.initial = Value("A note.");
                Port value { "value", PortKind::eResource, "Anything", false, "Something worked out inside a loop: a field, a matrix, a view, a buffer.", nullptr };
                types.push_back({ "Collect", "Flow", { std::move(value) },
                                  { { "out", PortKind::eValue, "vector", false, "All the numbers, one after another, as one flat list. Use this to fill a buffer.", nullptr },
                                    { "items", PortKind::eResource, "Anything", false, "A list with one item for each turn, such as matrices or images. Use this for a "
                                        "Group, a Repeat, a Zip or a ScriptFunction.", nullptr },
                                    { "count", PortKind::eValue, "number", false, "How many elements there are.", nullptr } },
                                  "Gathers the results of a loop into one list. Use it after a ForEach, a Repeat, a Zip or a Grid to have the value of every turn at "
                                  "once, such as the positions of all the lights or the cameras of all the faces. For a loop inside another, it gathers one list for each "
                                  "turn of the outer one.", nullptr });
                Port names = hinted({ "names", PortKind::eValue, "list", false, "The names of the values. Each adds an input, `field.<name>`.", nullptr }, "names");
                names.initial = Value(Value::List {});
                Port base { "base", PortKind::eValue, "bundle", false, "Another Bundle to start from. Values with the same name are replaced by those given here.", nullptr };
                base.optional = true;
                types.push_back({ "Bundle", "Flow", { std::move(names), std::move(base) },
                                  { { "out", PortKind::eValue, "bundle", false, "The Bundle.", nullptr } },
                                  "Groups several named values into one wire, such as a camera's view, projection and position. Wire it to a buffer's `fields` or a "
                                  "Draw's `push`, and each value goes to the field with the same name.", nullptr });
                Port taken { "of", PortKind::eValue, "bundle", false, "The Bundle to split, such as a ForEach's `element`.", nullptr };
                types.push_back({ "Unbundle", "Flow", { std::move(taken) }, {},
                                  "Splits a Bundle into its values, with an output for each name.", nullptr });
                types.push_back({ "Note", "Flow", { std::move(text) }, {}, "A comment on the graph. It does nothing.", nullptr });
                Port index { "index", PortKind::eValue, "number", false, "Which option to use, counting from 0. False is 0 and true is 1.", nullptr };
                index.initial = Value(0);
                Port option { "option[]", PortKind::eResource, "Anything", true, "An option: a resource or a value.", nullptr };
                types.push_back({ "Switch", "Flow", { std::move(index), std::move(option) }, { ResourcePort("out", "Anything") },
                                  "Chooses one of several things by number. The options can be resources, such as two images, or values.", nullptr });
                Port viewName { "name", PortKind::eValue, "string", false, "The name shown in the scene view's list. The node's id when not given.", nullptr };
                viewName.optional = true;
                Port viewPicture { "picture", PortKind::eResource, "Image", false, "The picture to show.", nullptr };
                types.push_back({ "DebugView", "Flow", { std::move(viewName), std::move(viewPicture) },
                                  { ResourcePort("out", "Image"), { "shown", PortKind::eValue, "bool", false, "True while the picture is shown. Wire it to the `enabled` "
                                        "of the passes that make it, so they only run then.", nullptr } },
                                  "Adds a picture to the list of views in the editor's scene view, such as a buffer of normals. Choosing it there shows that picture "
                                  "instead of the scene. It has no effect on the game.", nullptr });
            }
            types.push_back({ "ImageFile", "Resources",
                              { { "file", PortKind::eValue, "string", false, "The image file (png, jpg, hdr and others), in the project's assets folder or as a full path.", nullptr } },
                              { ResourcePort("out", "Image") },
                              "An image loaded from a file, with its mip levels. The textures of an entity's materials are loaded from its components and do not need this node.", nullptr });
            types.push_back({ "Script", "Resources", { hinted({ "script", PortKind::eValue, "string", false,
                                  "The class name of the ResourceScript.", nullptr }, "script") },
                              {},
                              "Images, buffers, views and samplers made by one of the project's ResourceScripts. Each is an output, by name. The script's fields are "
                              "inputs, `field.<name>`, and so is what each resource is made with, `<resource>.<input>`.", nullptr });
            types.push_back({ "Reference", "Resources", { hinted({ "node", PortKind::eValue, "string", false, "The id of the node to take the output from.", nullptr }, "node") },
                              { ResourcePort("out", "Resource") },
                              "Another node's output, without a wire across the graph. Use it to keep a page tidy or to use a node of another page.", nullptr });

            // ---- passes -------------------------------------------------------------------------------------------
            const auto Bool = [](std::string name, std::string doc) { return Port { std::move(name), PortKind::eValue, "bool", false, std::move(doc), nullptr }; };
            const auto Choice = [&](std::string name, std::vector<std::string> choices, std::string doc) {
                return chosen({ std::move(name), PortKind::eValue, "string", false, std::move(doc), nullptr }, std::move(choices));
            };
            const auto Vector = [&](std::string name, std::string doc) { return hinted({ std::move(name), PortKind::eValue, "vector", false, std::move(doc), nullptr }, "numbers"); };
            // A box of an image, a number each way: given whole as well, like anything in parts.
            const auto box = [&](std::vector<Port>& ports, const std::string& name, const std::string& doc) {
                ports.push_back(optional(Number(name + ".x", doc)));
                ports.push_back(optional(Number(name + ".y")));
                ports.push_back(optional(Number(name + ".z")));
            };
            types.push_back({ "Clear", "Passes", { ResourcePort("image", "Image"), hinted({ "color", PortKind::eValue, "vector", false, "The colour to fill with: red, "
                                        "green, blue and alpha. For an image of whole numbers, the numbers themselves.", nullptr }, "color"),
                                                   optional(Number("depth", "For a depth image, the depth to fill with: 1 when not given. Use 0 for reversed depth.")),
                                                   optional(Number("stencil", "For an image with a stencil, the value to fill it with: 0 to 255.")) }, {},
                              "Fills an image with one colour, or a depth image with one depth. It covers every mip level and layer. A Draw already clears what it draws "
                              "into, unless `load` is on.", nullptr });
            {
                std::vector<Port> ports { ResourcePort("source", "Image"), ResourcePort("destination", "Image"),
                                          optional(Choice("filter", { "eNearest", "eLinear" }, "How to scale: eLinear smooths, eNearest keeps the pixels sharp.")) };
                box(ports, "sourceOffset", "The corner of the area to copy from. The image's own corner when not given.");
                box(ports, "sourceExtent", "The size of the area to copy from. The whole image when not given.");
                box(ports, "destinationOffset", "The corner of the area to copy to.");
                box(ports, "destinationExtent", "The size of the area to copy to. The whole image when not given. The picture is scaled to fit it.");
                for (const char* name : { "sourceMip", "destinationMip", "sourceLayer", "destinationLayer" }) ports.push_back(optional(Number(name, "Which mip level or array layer of the image: the first when not given.")));
                ports.push_back(optional(Number("layers", "How many array layers: 1 when not given.")));
                types.push_back({ "Blit", "Passes", ports, {}, "Copies an image onto another, scaling it to fit. Blit to the Screen to show a picture.", nullptr });
                ports.erase(ports.begin() + 2);   // a resolve does not scale
                types.push_back({ "Resolve", "Passes", std::move(ports), {},
                                  "Turns a multisampled image into an ordinary one, averaging the samples of each pixel. It can write straight to the Screen.", nullptr });
            }
            types.push_back({ "Copy", "Passes", { ResourcePort("source", "Image"), ResourcePort("destination", "Image") }, {},
                              "Copies an image onto another of the same size, without scaling. To scale, or to copy to the Screen, use Blit.", nullptr });
            types.push_back({ "CopyBuffer", "Passes",
                              { ResourcePort("source", "Buffer"), ResourcePort("destination", "Buffer"),
                                optional(Number("bytes", "How many bytes to copy. As many as fit in both when not given.")),
                                optional(Number("sourceOffset", "The byte to start reading at.")), optional(Number("destinationOffset", "The byte to start writing at.")), optional(Number("idle", "When not zero, or true, the pass is skipped this frame. Wire a value here to run it only when needed.")) }, {},
                              "Copies bytes from one buffer to another. Unless told otherwise, it copies as much as fits in both.", nullptr });
            types.push_back({ "Keep", "Passes", { ResourcePort("of", "Resource", "The buffer or image to copy."), optional(Number("idle", "When not zero, or true, the "
                                        "pass is skipped this frame. Wire a value here to run it only when needed.")) },
                              { ResourcePort("out", "Resource", "The copy."),
                                { "valid", PortKind::eValue, "bool", false, "False until the first copy is made, and again after the size changes. Do not use the copy while it is false.", nullptr } },
                              "Keeps a copy of a buffer or an image as it is at this point of the frame. Later passes can read the copy while they write the original.", nullptr });
            // The frame before: a copy of what it is given made when every pass of the frame has run, read this frame.
            types.push_back({ "History", "Passes", { ResourcePort("of", "Resource", "The buffer or image to remember.") },
                              { ResourcePort("out", "Resource", "What it held at the end of the previous frame."),
                                { "valid", PortKind::eValue, "bool", false, "False on the first frame and after the size changes, when there is no previous frame.", nullptr } },
                              "A buffer or an image as it was at the end of the previous frame. Temporal effects read it while they write the new one. The copy is made "
                              "at the start of the frame, before any other pass.", nullptr });
            {
                std::vector<Port> ports { optional(ResourcePort("buffer", "Buffer", "The buffer to read from.")),
                                          optional(ResourcePort("image", "Image", "The image to read a pixel of, instead of a buffer.")),
                                          optional(Number("offset", "For a buffer: the byte to start at.")),
                                          optional(hinted({ "texel", PortKind::eValue, "vector", false, "For an image: which pixel, as x, y, and z or a layer.", nullptr }, "numbers")),
                                          optional(Number("mip", "For an image: which mip level.")),
                                          optional(Choice("type", { "eFloat", "eInt", "eUInt", "eVec2", "eVec3", "eVec4", "eIVec2", "eIVec4", "eUVec2", "eUVec4" },
                                                          "For a buffer: the type to read. eFloat when not given.")) };
                ports[5].initial = Value("eFloat");
                types.push_back({ "Readback", "Passes", std::move(ports),
                                  { { "out", PortKind::eValue, "value", false, "The value, as it was one or two frames ago.", nullptr },
                                    { "ready", PortKind::eValue, "bool", false, "False for the first frames, until a value has arrived.", nullptr } },
                                  "Reads a few numbers from a buffer, or one pixel of an image, back from the GPU as a value the graph can use. The value is one or two frames old.", nullptr });
            }
            {
                Port module = hinted({ "module", PortKind::eValue, "string", false, "The shader module: a .slang file among the project's shaders, by its name without "
                                        "the ending.", nullptr }, "module");
                Port entry = hinted({ "entry", PortKind::eValue, "string", false, "The entry point to run: a function marked [numthreads].", nullptr }, "entry");
                std::vector<Port> ports { std::move(module), std::move(entry),
                                          optional(Number("groups.x", "How many work groups to run in each direction.")), optional(Number("groups.y")), optional(Number("groups.z")),
                                          optional(hinted({ "cover", PortKind::eValue, "string", false, "The name of an image parameter. It then runs as many groups as "
                                        "cover that image, instead of `groups`.", nullptr }, "parameter")),
                                          optional(ResourcePort("indirect", "Buffer", "A buffer holding the number of groups, as three 32-bit numbers, instead of `groups`.")),
                                          optional(Number("indirectOffset", "The byte of the indirect buffer where the three numbers start.")),
                                          optional(Number("idle", "When not zero, or true, the pass is skipped this frame.")) };
                types.push_back({ "ComputePass", "Passes", std::move(ports), {},
                                  "Runs a compute shader: a ComputePipeline and a Dispatch in one node. The shader's parameters, push constants and specialization "
                                  "constants are inputs: `param.<name>`, `push.<name>` and `constant.<name>`.", nullptr });
            }
            types.push_back({ "ScriptPass", "Passes",
                              { hinted({ "script", PortKind::eValue, "string", false, "The class name of the PassScript.", nullptr }, "passScript"),
                                optional(Number("idle", "When not zero, or true, the pass is skipped this frame. Wire a value here to run it only when needed.")) },
                              {},
                              "A pass written as code, in one of the project's PassScripts. The script makes its own pipelines and records its own commands each frame. "
                              "The members it marks [NodeInput] are the inputs here, and those it marks [NodeOutput] the outputs.", nullptr });
            types.push_back({ "ClearBuffer", "Passes",
                              { ResourcePort("buffer", "Buffer"), optional(Number("offset", "The byte to start at.")), optional(Number("bytes", "How many bytes to clear. "
                                        "To the end of the buffer when not given.")), optional(Number("idle", "When not zero, or true, the pass is skipped this frame. "
                                        "Wire a value here to run it only when needed.")) }, {},
                              "Fills a buffer, or part of it, with zeros.", nullptr });
            for (const bool toImage : { true, false }) {
                std::vector<Port> ports { ResourcePort(toImage ? "buffer" : "image", toImage ? "Buffer" : "Image"), ResourcePort(toImage ? "image" : "buffer", toImage ? "Image" : "Buffer"),
                                          optional(Number("bufferOffset", "The byte of the buffer where the pixels start.")),
                                          optional(Number("bufferRowLength", "How many pixels one row takes in the buffer, if rows are padded. The width of the area when not given.")),
                                          optional(Number("bufferImageHeight", "How many rows one slice takes in the buffer. The height of the area when not given.")) };
                box(ports, "imageOffset", "The corner of the area in the image.");
                box(ports, "imageExtent", "The size of the area. The whole image when not given.");
                ports.push_back(optional(Number("mip", "Which mip level of the image.")));
                ports.push_back(optional(Number("layer", "The first array layer.")));
                ports.push_back(optional(Number("layers", "How many array layers: 1 when not given.")));
                types.push_back({ toImage ? "CopyBufferToImage" : "CopyImageToBuffer", "Passes", std::move(ports), {},
                                  toImage ? "Copies a buffer's bytes into an image, as pixels." : "Copies an image's pixels into a buffer, as bytes.", nullptr });
            }
            types.push_back({ "GenerateMipmaps", "Passes", { ResourcePort("image", "Image") }, {},
                              "Fills an image's smaller mip levels from its largest one.", nullptr });
            types.push_back({ "Pick", "Passes", { ResourcePort("ids", "Image", "A 32-bit whole number image where each pixel holds the number of the entity drawn there: a ForEach's `entityId`."),
                                          optional(ResourcePort("depth", "Image", "The depth image drawn with the ids. It gives the point clicked and the direction its surface faces.")) }, {},
                              "Lets a click in the scene view select an entity, by reading which entity was drawn at that pixel. It costs nothing in frames without a click.", nullptr });
            types.push_back({ "DebugDraw", "Passes",
                              { ResourcePort("image", "Image", "The picture to draw over."),
                                optional(ResourcePort("depth", "Image", "A depth image, so that shapes behind things are hidden. When not wired, they are drawn on top of everything.")) }, {},
                              "Draws the scene's debug shapes over a picture: the gizmo, cameras, lights, and what DebugShapes nodes add. They are seen through the main camera.", nullptr });
            types.push_back({ "Dispatch", "Passes",
                              { ResourcePort("pipeline", "ComputePipeline"),
                                optional(Number("groups.x", "How many work groups to run in each direction, rounded up. To cover an image, divide its size by the "
                                        "pipeline's `numThreads`, or use `cover`.")), optional(Number("groups.y")), optional(Number("groups.z")),
                                optional(hinted({ "cover", PortKind::eValue, "string", false, "The name of an image parameter. It then runs as many groups as cover that "
                                        "image, instead of `groups`.", nullptr }, "parameter")),
                                optional(Number("groupSize.x", "With `cover`: how many pixels one group handles. The pipeline's `numThreads` when not given.")), optional(Number("groupSize.y")), optional(Number("groupSize.z")),
                                optional(ResourcePort("indirect", "Buffer", "A buffer holding the number of groups, as three 32-bit numbers, instead of `groups`. An "
                                        "earlier pass can write it. It needs eIndirect in its usage.")),
                                optional(Number("indirectOffset", "The byte of the indirect buffer where the three numbers start.")), optional(Number("idle", "When not zero, or true, the pass is skipped this frame. Wire a value here to run it only when needed.")),
                                optional({ "entities", PortKind::eValue, "entities", false, "Run for every entity of a Filter in a single dispatch. The entity's position "
                                        "in the Filter is SV_GroupID.z / groups.z, and its data is in the buffer the shader marks [entity(\"PER_INSTANCE\")]. Its images "
                                        "are there as bindless indices.", nullptr }),
                                optional({ "push", PortKind::eValue, "bundle", false, "A Bundle that fills every push constant with the same name, such as a ForEach's "
                                        "`element`. One wired on its own takes its own wire.", nullptr }) }, {},
                              "Runs a compute pipeline. Parameters and push constants the pipeline leaves unwired are given here, as `param.<name>` and `push.<name>`. If "
                              "they are wired from a ForEach, it runs once for each entity.", nullptr });
            types.push_back({ "TraceRays", "Passes",
                              { ResourcePort("pipeline", "RayTracingPipeline"),
                                optional(Number("size.x", "How many rays to trace in each direction, usually one for each pixel of the image.")), optional(Number("size.y")), optional(Number("size.z")),
                                optional(hinted({ "cover", PortKind::eValue, "string", false, "The name of an image parameter. It then traces one ray for each pixel of "
                                        "that image, instead of `size`.", nullptr }, "parameter")), optional(Number("idle", "When not zero, or true, the pass is skipped "
                                        "this frame. Wire a value here to run it only when needed.")),
                                optional({ "push", PortKind::eValue, "bundle", false, "A Bundle that fills every push constant with the same name, such as a ForEach's "
                                        "`element`. One wired on its own takes its own wire.", nullptr }),
                                optional({ "entities", PortKind::eValue, "entities", false, "The entities the rays can hit: the Filter the RayScene was made from. It "
                                        "fills the buffer the shader marks [entity(\"PER_INSTANCE\")], such as their materials. Read it with InstanceID().", nullptr }) }, {},
                              "Runs a ray tracing pipeline. Parameters and push constants the pipeline leaves unwired are given here, as `param.<name>` and "
                              "`push.<name>`. If they are wired from a ForEach, it runs once for each entity.", nullptr });
            {
                const std::vector<std::string> loads { "eClear", "eLoad", "eDontCare" }, stores { "eStore", "eDontCare" };
                const std::vector<std::string> compares { "eNever", "eLess", "eEqual", "eLessOrEqual", "eGreater", "eNotEqual", "eGreaterOrEqual", "eAlways" };
                std::vector<Port> ports {
                    ResourcePort("pipeline", "GraphicsPipeline"),
                    optional(ResourcePort("framebuffer", "Framebuffer", "The framebuffer to draw into. The pipeline's own when not wired.")),
                    optional(ResourcePort("mesh", "Mesh", "The mesh to draw: a Primitive, or a Filter's `Mesh.mesh` to draw each entity's. Leave it empty when the vertex "
                                        "shader makes its own vertices.")),
                    optional(Bool("batched", "Draw all the entities in one indirect draw, which is much faster for many of them. The shader reads each entity's data from "
                                        "the buffer marked [entity(\"PER_INSTANCE\")], not from push constants. With `cull`, entities out of sight are skipped on the GPU.")),
                    optional(Bool("compacted", "Read the instances from a compacted buffer, given as `drawnInstances`, that holds only the visible ones: CullInSight's "
                                        "`drawn`. A batched Draw with `cull` does this by itself.")),
                    optional(Choice("command", { "eAuto", "eDraw", "eDrawIndexed", "eDrawMeshTasks", "eDrawIndirect", "eDrawIndexedIndirect", "eDrawIndirectCount",
                                                 "eDrawIndexedIndirectCount", "eDrawMeshTasksIndirect" },
                                    "Which draw command to use. eAuto chooses from the mesh and the pipeline. The indirect ones read what to draw from the `indirect` buffer.")),
                    optional(Number("vertexCount", "How many vertices to draw, or indices when the mesh has them. The whole mesh when not given, or 3 without a mesh: one triangle.")),
                    optional(Number("firstVertex", "The first vertex to draw, or the first index when the mesh has them.")),
                    optional(Number("vertexOffset", "A number added to every index.")),
                    optional(Number("instances", "How many instances to draw: 1 when not given.")),
                    optional(Number("firstInstance", "The number of the first instance.")),
                    optional(Number("tasks.x", "With mesh shaders: how many task or mesh shader groups to run in each direction.")), optional(Number("tasks.y")), optional(Number("tasks.z")),
                    optional(ResourcePort("indirect", "Buffer", "The buffer an indirect command reads its draws from, such as an IndirectDraws' `commands`. It needs eIndirect in its usage.")),
                    optional(Number("indirectOffset", "The byte of the indirect buffer where the first draw starts.")),
                    optional(Number("drawCount", "How many draws to read from the indirect buffer: 1 when not given. With a `count` buffer, the most to read.")),
                    optional(Number("stride", "The bytes from one draw in the indirect buffer to the next. They follow each other directly when not given.")),
                    optional(ResourcePort("count", "Buffer", "For the IndirectCount commands: a buffer holding the number of draws, as a 32-bit number.")),
                    optional(Number("countOffset", "The byte of the count buffer where the number is.")),
                    optional(Bool("load", "Draw over what the framebuffer already holds. When off, it is cleared first.")),
                    optional(Choice("colorLoad", loads, "How the colour attachments start: cleared, kept (eLoad) or undefined (eDontCare, when every pixel will be drawn).")),
                    optional(Choice("depthLoad", loads, "How the depth attachment starts: cleared, kept or undefined.")),
                    optional(Choice("stencilLoad", loads, "How the stencil attachment starts: cleared, kept or undefined.")),
                    optional(Choice("colorStore", stores, "Whether the colour is kept after drawing. Use eDontCare when nothing reads it later.")),
                    optional(Choice("depthStore", stores, "Whether the depth is kept after drawing.")),
                    optional(Choice("stencilStore", stores, "Whether the stencil is kept after drawing.")),
                    optional(hinted({ "clearColor", PortKind::eValue, "vector", false, "The colour to clear to, instead of the framebuffer's.", nullptr }, "color")),
                    optional(Number("clearDepth", "The depth to clear to, instead of the framebuffer's.")),
                    optional(Number("clearStencil", "The stencil value to clear to.")),
                    optional(Vector("viewport", "The part of the framebuffer to draw into: x, y, width and height. All of it when not given.")),
                    optional(Vector("scissor", "Nothing is drawn outside this box: x, y, width and height. The whole framebuffer when not given.")),
                    optional(Choice("cullMode", { "eNone", "eFront", "eBack", "eFrontAndBack" }, "Which faces are skipped, instead of the pipeline's setting.")),
                    optional(Choice("frontFace", { "eCounterClockwise", "eClockwise" }, "Which winding order counts as the front, instead of the pipeline's setting.")),
                    optional(Bool("depthTest", "Whether things behind others are hidden, instead of the pipeline's setting.")),
                    optional(Bool("depthWrite", "Whether depth is written, instead of the pipeline's setting.")),
                    optional(Choice("depthCompare", compares, "How depth is compared, instead of the pipeline's setting.")),
                    optional(Vector("depthBias", "Moves the depth of what is drawn, to avoid shadow acne: a constant, a clamp and a slope factor.")),
                    optional(Number("lineWidth", "The width of lines, in pixels.")),
                    optional(hinted({ "blendConstants", PortKind::eValue, "vector", false, "The constant colour for blending modes that use one.", nullptr }, "color")),
                    optional(Bool("stencilTest", "Whether the stencil test is on, instead of the pipeline's setting.")),
                    optional(Number("stencilReference", "The value the stencil test compares with and writes.")),
                    optional(Number("stencilCompareMask", "Which bits of the stencil are compared.")),
                    optional(Number("stencilWriteMask", "Which bits of the stencil are written.")),
                    optional(Bool("rasterizerDiscard", "Run only the vertex stages, and draw nothing.")),
                    optional(Bool("primitiveRestart", "Whether the largest possible index starts a new strip.")),
                    optional(hinted({ "cull", PortKind::eValue, "matrix", false, "Skip entities that are out of sight of this matrix: a camera's viewProjection or a "
                                        "light's matrices. Meshes whose bounds are not known are always drawn.", nullptr }, "numbers")),
                    optional(Number("cullIndex", "Which matrix to use, counting from 0, when `cull` has several.")),
                    optional(hinted({ "idle", PortKind::eValue, "vector", false, "Skip this draw while the number is not zero, keeping what was drawn before. With a "
                                        "list, such as a PointShadows' `idle`, `cullIndex` chooses the number.", nullptr }, "matrix")),
                    optional(Bool("whenChanged", "Draw only when something changed: the entities, their transforms, the `cull` matrix or the push constants. This suits "
                                        "shadow maps of things that stand still. Changes inside buffers are not noticed, so wire the camera or light matrix to `cull` too.")),
                    optional({ "push", PortKind::eValue, "bundle", false, "A Bundle that fills every push constant with the same name, such as a ForEach's `element`. One "
                                        "wired on its own takes its own wire.", nullptr }) };
                types.push_back({ "Draw", "Passes", std::move(ports), {},
                                  "Draws a mesh with a graphics pipeline into a framebuffer. Parameters and push constants the pipeline leaves unwired are given here, as "
                                  "`param.<name>` and `push.<name>`. If the mesh or any of those is wired from a ForEach or a Filter, it draws once for each entity.", nullptr });
            }
            // ---- colour, turns, the frame before, and what the device can do ------------------------------------------
            {
                const std::vector<std::string> spaces { "eSrgb", "eLinear", "eGamma22", "eHsv", "eKelvin" };
                Port color = hinted(Any("color", "The colour to convert. Alpha is kept as it is. With eKelvin, it is a temperature: 6500 is daylight."), "color");
                Port from = chosen({ "from", PortKind::eValue, "string", false, "The colour space to convert from. eSrgb is a picked colour, eLinear is for lighting, "
                                        "eGamma22 is a simple power of 2.2, eHsv is hue (0 to 1), saturation and value, and eKelvin is a temperature.", nullptr }, spaces);
                from.initial = Value("eSrgb");
                Port to = chosen({ "to", PortKind::eValue, "string", false, "The colour space to convert to: any but eKelvin.", nullptr }, { "eLinear", "eSrgb", "eGamma22", "eHsv" });
                to.initial = Value("eLinear");
                types.push_back({ "ColorConvert", "Values", { std::move(color), std::move(from), std::move(to) },
                                  { { "out", PortKind::eValue, "vector", false, "The converted colour.", nullptr },
                                    { "luminance", PortKind::eValue, "number", false, "How bright the colour is (linear, Rec. 709).", nullptr } },
                                  "Converts a colour from one colour space to another: sRGB, linear, gamma 2.2 or HSV. It can also turn a temperature in kelvin into a "
                                  "colour. A picked colour is sRGB, and lighting needs linear.", nullptr });

                // Turns as quaternions: x, y, z and w, as an entity's `orientation` is.
                const auto quaternion = [&](std::string name) { return Port { std::move(name), PortKind::eValue, "vector", false, "A quaternion: x, y, z, w.", nullptr }; };
                value("QuatFromEuler", { Any("rotation", "The angles in degrees, applied round x, then y, then z.") }, "vector", "A rotation given as three angles in degrees, as a quaternion.");
                value("QuatFromAxisAngle", { Any("axis", "The axis to rotate round."), Number("angle", "The angle, in degrees.") }, "vector", "A rotation round an axis "
                                        "by an angle in degrees, as a quaternion.");
                value("QuatToEuler", { quaternion("q") }, "vector", "A quaternion as three angles in degrees, in the same order as an entity's rotation.");
                value("QuatToMatrix", { quaternion("q") }, "matrix", "A quaternion as a 4x4 rotation matrix.");
                value("QuatMultiply", { quaternion("a"), quaternion("b") }, "vector", "Combines two rotations. The result applies b first, then a.");
                value("QuatInverse", { quaternion("q") }, "vector", "The opposite rotation: the one that undoes a quaternion.");
                value("QuatSlerp", { quaternion("a"), quaternion("b"), Number("t") }, "vector", "Blends between two rotations at a steady speed, taking the shortest way. "
                                        "It gives a when t is 0 and b when t is 1.");
                value("QuatRotate", { quaternion("q"), Any("vector", "The vector to rotate.") }, "vector", "Rotates a vector by a quaternion.");

                Port size { "size", PortKind::eValue, "vector", false, "The size of the picture in pixels, such as a Screen's `size`.", nullptr };
                Port phases = Number("phases", "How many different shifts there are before they repeat: 8 when not given.");
                phases.optional = true;
                phases.initial = Value(8);
                Port projection { "projection", PortKind::eValue, "matrix", false, "The projection to shift, such as a Perspective's.", nullptr };
                projection.optional = true;
                types.push_back({ "Jitter", "Cameras", { Number("frame", "The number of the frame: a Time node's `frame`."), std::move(phases), std::move(size), std::move(projection) },
                                  { { "pixels", PortKind::eValue, "vector", false, "The shift in pixels: x and y, each from -0.5 to 0.5.", nullptr },
                                    { "clip", PortKind::eValue, "vector", false, "The same shift in clip space: 2 * pixels / size.", nullptr },
                                    { "jittered", PortKind::eValue, "matrix", false, "The shifted projection. Draw the scene with this one.", nullptr },
                                    { "index", PortKind::eValue, "number", false, "Which of the shifts this is, counting from 0.", nullptr } },
                                  "Shifts a projection by less than a pixel, differently each frame. Draw with `jittered` so that temporal antialiasing can build a "
                                  "smoother picture out of several frames. The shifts follow a Halton (2, 3) sequence.", nullptr });

                Port last = Any("value", "The value to remember: a number, a vector or a matrix.");
                types.push_back({ "LastFrame", "Flow", { std::move(last) },
                                  { { "out", PortKind::eValue, "value", false, "The value in the previous frame. On the first frame, the current one.", nullptr },
                                    { "valid", PortKind::eValue, "bool", false, "False on the first frame, when there is no previous one.", nullptr } },
                                  "The value its input had in the previous frame. For example, last frame's viewProjection, to work out motion vectors.", nullptr });

                std::vector<std::string> features;
                for (const char* feature : { "eMeshShader", "eRayTracing", "eShaderFloat64", "eShaderInt64", "eShaderInt16", "eShaderFloat16", "eInt64Atomics",
                                             "eAtomicFloat32", "eAtomicFloat64", "eMultiDrawIndirect", "eDrawIndirectCount", "eGeometryShader", "eTessellationShader",
                                             "eFillModeNonSolid", "eWideLines", "eSamplerAnisotropy", "eAsyncCompute" })
                    features.emplace_back(feature);
                types.push_back({ "DeviceSupports", "Values", { chosen({ "feature", PortKind::eValue, "string", false, "The feature to ask about.", nullptr }, std::move(features)) },
                                  { { "out", PortKind::eValue, "bool", false, "True when the GPU supports it.", nullptr } },
                                  "Whether the GPU supports a feature, such as mesh shaders or ray tracing. Wire it to a Switch to use something else where it does not.", nullptr });
                types.back().inputs.front().initial = Value("eMeshShader");
            }
            // ---- what is read of the entities as a whole, written into them, and drawn to see them ---------------------
            {
                Port of { "entities", PortKind::eValue, "entities", false, "The entities, from an Entities node or a Filter.", nullptr };
                types.push_back({ "SceneBounds", "Scene", { of },
                                  { { "min", PortKind::eValue, "vector", false, "The smallest corner of the box. An entity without a mesh counts as a point.", nullptr },
                                    { "max", PortKind::eValue, "vector", false, "The largest corner of the box.", nullptr },
                                    { "center", PortKind::eValue, "vector", false, "The centre of the box.", nullptr },
                                    { "radius", PortKind::eValue, "number", false, "The radius of a sphere round the box.", nullptr },
                                    { "count", PortKind::eValue, "number", false, "How many there are.", nullptr } },
                                  "The box that encloses a set of entities, with its centre and radius. Wire it to the bounds of a ShadowCascades, or use it to frame a camera.", nullptr });
                Port component = hinted({ "component", PortKind::eValue, "string", false, "The component to write to.", nullptr }, "component");
                Port field { "field", PortKind::eValue, "string", false, "The field to write, by name.", nullptr };
                Port entity = hinted({ "entity", PortKind::eValue, "string", false, "The entity's name. When not given, it is the first with the component.", nullptr }, "entity");
                entity.optional = true;
                types.push_back({ "WriteComponent", "Scene", { std::move(component), std::move(field), std::move(entity), Any("value", "The value to write.") },
                                  { { "written", PortKind::eValue, "bool", false, "True when there was an entity to write to.", nullptr } },
                                  "Writes a value into a field of an entity's component, for a script to read or the inspector to show. It writes only when the value changes.", nullptr });

                Port kind = chosen({ "kind", PortKind::eValue, "string", false, "The shape to draw. eLine and eArrow use `from` and `to`, eBox uses `min` and `max`, and "
                                        "eSphere uses `center` and `radius`. eFrustum shows what a viewProjection `matrix` sees, eAxes a transform, and eTransformedBox a "
                                        "cube from -1 to 1 placed by `matrix`.", nullptr }, { "eLine", "eArrow", "eBox", "eSphere", "eFrustum", "eAxes", "eTransformedBox" });
                kind.initial = Value("eFrustum");
                const auto given = [&](std::string name, std::string type, std::string doc) {
                    Port port { std::move(name), PortKind::eValue, std::move(type), false, std::move(doc), nullptr };
                    port.optional = true;
                    return port;
                };
                Port color = hinted(given("color", "vector", "The colour of the lines: red, green, blue and alpha."), "color");
                color.initial = Value(Value::List { 1, 1, 0, 1 });
                types.push_back({ "DebugShapes", "Flow",
                                  { std::move(kind), given("from", "vector", "Where the line starts. Give several points to draw several lines."),
                                    given("to", "vector", "Where the line ends."), given("min", "vector", "The smallest corner of the box."), given("max", "vector", "The largest corner of the box."),
                                    given("center", "vector", "The centre of the sphere."), given("radius", "value", "The radius of the sphere: one for all, or one for each."),
                                    given("matrix", "matrix", "The matrix. Give several to draw several shapes, such as a ShadowCascades' `matrices`."),
                                    given("size", "number", "The length of the axes: 1 when not given."), std::move(color) },
                                  {},
                                  "Draws lines, boxes, spheres or frusta in the scene, at places given by values. They are for checking things while you work, and need a "
                                  "DebugDraw pass to be visible.", nullptr });
            }
            // What is worked out of values, by what kind of working out it is: a list of them all is too long to look down.
            static const std::set<std::string_view> vectors { "Length", "Normalize", "Dot", "Cross", "Distance", "Reflect", "Refract", "Project", "ColorConvert" };
            static const std::set<std::string_view> logic { "Less", "LessOrEqual", "Greater", "GreaterOrEqual", "Equal", "NotEqual", "Not", "And", "Or", "Xor", "Select", "Any", "All" };
            static const std::set<std::string_view> plain { "Bool", "String", "Color", "Constant", "DeviceSupports", "Split", "ImageExtent", "VertexLayout", "Append", "Slice",
                                                            "Float", "Double", "Int", "UInt", "Vec2", "Vec3", "Vec4", "IVec2", "IVec3", "IVec4", "UVec2", "UVec3", "UVec4" };
            static const std::set<std::string_view> matrices { "MatrixMultiply", "MatrixInverse", "MatrixTranspose", "MatrixDeterminant", "MatrixTranslate", "MatrixRotate",
                                                               "MatrixAxisAngle", "MatrixScale", "MatrixCompose", "TransformPoint", "TransformDirection", "TransformPlane",
                                                               "QuatFromEuler", "QuatFromAxisAngle", "QuatToEuler", "QuatToMatrix", "QuatMultiply", "QuatInverse", "QuatSlerp", "QuatRotate" };
            for (auto& type : types) Describe(type);    // before what they give is told from what they are given
            for (auto& type : types) {
                if (type.category == "Values" && !plain.contains(type.name))
                    type.category = vectors.contains(type.name) || matrices.contains(type.name) ? "Vectors" : logic.contains(type.name) ? "Logic" : "Math";
                if (type.keywords.empty()) type.keywords = Keywords(type.name);
                type.icon = IconOf(type.name, type.category);
                type.level = LevelOf(type);
                type.composite = type.name == "Function";
                for (auto& port : type.inputs) Limit(type.name, port);
                Shaped(type);
                Group(type);
                if (type.category == "Passes") {
                    Port enabled { "enabled", PortKind::eValue, "bool", false, "Turn it off to skip this pass.", nullptr };
                    enabled.optional = true;
                    enabled.initial = Value(true);
                    type.inputs.push_back(std::move(enabled));
                    Port views { "views", PortKind::eValue, "string", false, "Where this pass runs: everywhere, only in the game, or only in the editor's scene view.", nullptr };
                    views.optional = true;
                    views.choices = { "all", "game", "editor" };
                    views.initial = Value("all");
                    type.inputs.push_back(std::move(views));
                    // What records compute dispatches and copies only may run on the async compute queue, beside the
                    // graphics passes it does not depend on (kor::PassBuilder::AsyncCompute).
                    if (RunsAsync(type.name)) {
                        Port async { "async", PortKind::eValue, "bool", false,
                                     "Run it on the async compute queue, at the same time as graphics passes it does not depend on. Without such a queue, it runs in order as usual.", nullptr };
                        async.optional = true;
                        async.initial = Value(false);
                        type.inputs.push_back(std::move(async));
                    }
                }
                if (!type.builder)
                    for (auto& port : type.inputs)
                        if (port.initial.IsNull()) port.initial = Initial(type.name, port.name);
                // Where each input is set. A number, a truth, a vector or a colour of what works values out is set on the
                // node, where it is read; so is a pass's being on, a loop's count. What only a node can make —
                // a struct, a matrix, a vertex layout — is wired, from the node that sets it up. The rest is the inspector's.
                static const std::set<std::string_view> worked { "Values", "Math", "Vectors", "Logic", "Cameras", "Random" };
                static const std::set<std::string_view> lenses { "ShadowCascades", "PointShadows", "SpotShadows" };
                for (auto& port : type.inputs) {
                    if (port.kind != PortKind::eValue) continue;
                    const bool small = port.type == "number" || port.type == "bool" || port.type == "vector" || port.type == "value" || port.editor == "color";
                    if (port.type == "struct KoralVertexLayout") { port.place = Placement::eWire; port.companion = "VertexLayout"; }
                    else if (port.type == "struct" || port.type == "matrix" || port.type == "entities" || port.type == "bundle") port.place = Placement::eWire;
                    else if (lenses.contains(type.name)) port.place = Placement::eInspector;
                    else if (worked.contains(type.category) && type.name != "VertexLayout" && (small || !port.choices.empty() || type.name == "String")) port.place = Placement::eNode;
                    else if (((type.name == "Repeat" || type.name == "Group") && (port.name == "count" || port.name == "size")) || (type.name == "Item" && port.name == "index") || type.name == "Grid" || (type.name == "Switch" && port.name == "index")
                             || (type.name == "Clear" && port.name == "color") || (type.name == "DebugView" && port.name == "name")) port.place = Placement::eNode;
                }
                if (type.name == "Collect")
                    for (auto& port : type.inputs) port.place = Placement::eWire;
                if (matrices.contains(type.name))       // a matrix is wired: none is typed in
                    for (auto& port : type.inputs)
                        if (port.name == "a" || port.name == "b" || port.name == "matrix") port.place = Placement::eWire;
                // What a node gives besides what it makes: each of its values, the parts of one thing as one, and what
                // the object it made says of itself. There to be asked for: none is shown until it is.
                std::vector<Port> more;
                const auto offer = [&](std::string name, std::string kind, std::string doc) {
                    const auto taken = [&](const std::vector<Port>& ports) { return std::ranges::find(ports, name, &Port::name) != ports.end(); };
                    if (taken(type.outputs) || taken(more)) return;
                    Port port { std::move(name), PortKind::eValue, std::move(kind), false, std::move(doc), nullptr };
                    port.optional = true;
                    more.push_back(std::move(port));
                };
                const std::string made = type.outputs.empty() ? std::string() : type.outputs.front().type;
                if (made == "Image" || made == "ImageView") {
                    offer("size", "vector", "The width and height, in pixels.");
                    offer("extent", "vector", "The width, height and depth, in pixels.");
                    offer("width", "number", "The width, in pixels.");
                    offer("height", "number", "The height, in pixels.");
                    offer("depth", "number", "The depth, in pixels.");
                    offer("mipLevels", "number", "How many mip levels it has.");
                    offer("arrayLayers", "number", "How many layers it has.");
                } else if (made == "Buffer") {
                    offer("bytes", "number", "The size, in bytes.");
                } else if (made == "Framebuffer") {
                    offer("size", "vector", "The width and height, in pixels.");
                    offer("width", "number", "The width, in pixels.");
                    offer("height", "number", "The height, in pixels.");
                } else if (made == "ComputePipeline") {
                    offer("numThreads", "vector", "The size of the shader's work group, [numthreads(x, y, z)]. Divide an image's size by it to get the number of groups that cover the image.");
                } else if (made == "GraphicsPipeline") {
                    offer("layout", "struct KoralVertexLayout", "The vertex layout it uses. Wire it to a Filter's `HasAttributes.required` to keep only the meshes it can draw.");
                } else if (made == "Mesh") {
                    offer("vertexCount", "number", "How many vertices it has.");
                    offer("indexCount", "number", "How many indices it has; 0 when it has none.");
                }
                for (const auto& port : type.inputs) {
                    if (port.kind != PortKind::eValue || port.repeatable) continue;
                    if (port.name.size() > 2 && port.name[port.name.size() - 2] == '.' && std::string_view("xyzw").find(port.name.back()) != std::string_view::npos)
                        offer(port.name.substr(0, port.name.size() - 2), "vector", "The whole vector.");
                    offer(port.name, port.type, std::format("The node's `{}`, for other nodes to use. {}", port.name, port.doc));
                }
                type.outputs.insert(type.outputs.end(), more.begin(), more.end());
                // An input in parts can be given whole: `groups` for `groups.x`, `.y` and `.z`, so a vector worked
                // out elsewhere goes in on one wire. There to be asked for, like any other that is not needed.
                for (std::size_t i = 0; i < type.inputs.size(); ++i) {
                    const Port& part = type.inputs[i];
                    if (part.kind != PortKind::eValue || part.repeatable || part.type != "number" || !part.name.ends_with(".x")) continue;
                    const std::string name = part.name.substr(0, part.name.size() - 2);
                    if (name.find('[') != std::string::npos || std::ranges::find(type.inputs, name, &Port::name) != type.inputs.end()) continue;
                    Port whole { name, PortKind::eValue, "vector", false, std::format("{} Given as one vector instead of x, y and z.", name == "extent" ? "The size, in pixels." : part.doc), nullptr };
                    whole.optional = true;
                    whole.mode = part.mode;
                    whole.editor = "vector";
                    whole.min = part.min;       // each of it as its parts are
                    whole.max = part.max;
                    whole.logarithmic = part.logarithmic;
                    whole.integer = part.integer;
                    whole.group = part.group;
                    whole.when = part.when;
                    type.inputs.insert(type.inputs.begin() + static_cast<std::ptrdiff_t>(i), std::move(whole));
                    ++i;
                }
            }
            return types;
        }
    }

    bool IsRepeat(const std::string_view type) { return type == "Repeat" || type == "Zip"; }

    bool RunsAsync(const std::string_view type)
    {
        return type == "Dispatch" || type == "ScriptPass" || type == "CopyBuffer" || type == "ClearBuffer" || type == "Copy" || type == "CopyBufferToImage" || type == "CopyImageToBuffer";
    }

    Shape ShapeNamed(const std::string_view name)
    {
        if (name == "Float") return { Scalar::eFloat, 1 };
        if (name == "Double") return { Scalar::eDouble, 1 };
        if (name == "Int") return { Scalar::eInt, 1 };
        if (name == "UInt") return { Scalar::eUInt, 1 };
        if (name == "Bool") return { Scalar::eBool, 1 };
        const auto vector = [&](const std::string_view prefix, const Scalar scalar) -> Shape {
            if (name.size() != prefix.size() + 1 || !name.starts_with(prefix) || name.back() < '2' || name.back() > '4') return {};
            return { scalar, static_cast<std::uint8_t>(name.back() - '0') };
        };
        for (const auto& [prefix, scalar] : { std::pair { "Vec", Scalar::eFloat }, { "IVec", Scalar::eInt }, { "UVec", Scalar::eUInt } })
            if (const Shape shape = vector(prefix, scalar); shape.Known()) return shape;
        return {};
    }

    std::string ShapeName(const Shape shape)
    {
        const bool one = shape.components == 1;
        switch (shape.scalar) {
            case Scalar::eFloat: return one ? "Float" : std::format("Vec{}", shape.components);
            case Scalar::eDouble: return one ? "Double" : std::format("Double{}", shape.components);
            case Scalar::eInt: return one ? "Int" : std::format("IVec{}", shape.components);
            case Scalar::eUInt: return one ? "UInt" : std::format("UVec{}", shape.components);
            case Scalar::eBool: return one ? "Bool" : std::format("Bool{}", shape.components);
            case Scalar::eNone: break;
        }
        return {};
    }

    Value Conform(const Value& value, const Shape shape)
    {
        if (!shape.Known()) return value;
        const auto number = [&](const Value& each) -> Value {
            double n;
            if (const double* given = each.Number()) n = *given;
            else if (const bool* flag = each.Bool()) n = *flag ? 1.0 : 0.0;
            else return each;
            switch (shape.scalar) {
                case Scalar::eFloat: return static_cast<double>(static_cast<float>(n));
                case Scalar::eInt: return std::clamp(std::round(n), -2147483648.0, 2147483647.0);
                case Scalar::eUInt: return std::clamp(std::round(n), 0.0, 4294967295.0);
                case Scalar::eBool: return n != 0.0;
                default: return n;
            }
        };
        const auto* items = value.Items();
        if (shape.components == 1) return items ? (items->empty() ? value : number(items->front())) : number(value);
        if (!items && !value.Number() && !value.Bool()) return value;
        Value::List made;
        for (std::size_t i = 0; i < shape.components; ++i)
            made.push_back(items ? (i < items->size() ? number((*items)[i]) : number(Value(0.0))) : number(value));
        return Value(std::move(made));
    }

    bool Applies(const Port& port, const Node& node)
    {
        if (port.when.input.empty()) return true;
        Value is;
        if (const auto given = node.inputs.find(port.when.input); given != node.inputs.end()) {
            if (given->second.link) return true;        // what is wired in is known only as it runs
            is = given->second.value;
        } else if (const NodeType* type = FindType(node.type)) {
            if (const auto starts = std::ranges::find(type->inputs, port.when.input, &Port::name); starts != type->inputs.end()) is = starts->initial;
        }
        if (is.IsNull()) return true;
        return std::ranges::contains(port.when.values, is);
    }

    NumberLimits LimitsOf(const std::string_view structName, const std::string_view field)
    {
        constexpr float any = std::numeric_limits<float>::infinity();
        static const std::map<std::pair<std::string_view, std::string_view>, NumberLimits> known {
            // Where a vertex's numbers are: a binding of the few there are, a byte of a stride, one to four numbers.
            { { "KoralVertexBinding", "binding" }, { 0.f, 31.f } }, { { "KoralVertexBinding", "stride" }, { 0.f, 2048.f } },
            { { "KoralVertexAttribute", "binding" }, { 0.f, 31.f } }, { { "KoralVertexAttribute", "offset" }, { 0.f, 2047.f } },
            { { "KoralVertexAttribute", "channelCount" }, { 1.f, 4.f } }, { { "KoralVertexAttribute", "location" }, { -1.f, 31.f } },
            { { "KoralVertexAttribute", "locations" }, { 0.f, 16.f } }, { { "KoralVertexAttribute", "locationStride" }, { 0.f, 2048.f } },
            { { "KoralVertexLayout", "positionAttribute" }, { -1.f, 31.f } },
            // How it is drawn: lines some pixels wide, a share of the samples shaded, a depth between near and far.
            { { "KoralRasterizationState", "lineWidth" }, { 0.f, 64.f } },
            { { "KoralMultisampleState", "minSampleShading" }, { 0.f, 1.f } },
            { { "KoralDepthStencilState", "minDepth" }, { 0.f, 1.f } }, { { "KoralDepthStencilState", "maxDepth" }, { 0.f, 1.f } },
            { { "KoralStencilOpState", "compareMask" }, { 0.f, 255.f } }, { { "KoralStencilOpState", "writeMask" }, { 0.f, 255.f } },
            { { "KoralStencilOpState", "reference" }, { 0.f, 255.f } },
            { { "KoralClearColor", "components" }, { 1.f, 4.f } },
        };
        const auto it = known.find({ structName, field });
        return it == known.end() ? NumberLimits { -any, any, false } : it->second;
    }

    const std::vector<NodeType>& Catalog()
    {
        static const std::vector<NodeType> types = Build();
        return types;
    }

    std::string_view LayoutTypeOf(const std::string_view fieldType)
    {
        static const std::map<std::string_view, std::string_view> layouts {
            { "f32", "eFloat" }, { "f64", "eFloat" }, { "i32", "eInt" }, { "u32", "eUInt" }, { "bool", "eBool" }, { "bool32", "eBool" },
            { "vec2", "eVec2" }, { "vec3", "eVec3" }, { "vec4", "eVec4" }, { "quat", "eVec4" }, { "ivec2", "eIVec2" }, { "ivec3", "eIVec3" }, { "ivec4", "eIVec4" },
            { "uvec2", "eUVec2" }, { "uvec3", "eUVec3" }, { "uvec4", "eUVec4" }, { "mat4", "eMat4" } };
        const auto it = layouts.find(fieldType);
        return it == layouts.end() ? std::string_view {} : it->second;
    }

    const std::vector<std::pair<std::string_view, std::string_view>>& PlaceFields()
    {
        static const std::vector<std::pair<std::string_view, std::string_view>> places {
            { "worldPosition", "eVec3" }, { "forward", "eVec3" }, { "up", "eVec3" }, { "right", "eVec3" }, { "position", "eVec3" }, { "rotation", "eVec3" },
            { "scale", "eVec3" }, { "orientation", "eVec4" }, { "matrix", "eMat4" }, { "normalMatrix", "eMat4" }, { "previousMatrix", "eMat4" }, { "entityId", "eUInt" } };
        return places;
    }

    bool PlacedByDefault(const std::string_view name) { return name == "worldPosition" || name == "forward" || name == "matrix"; }

    std::string_view LevelName(const Level level)
    {
        switch (level) {
        case Level::eValue: return "value";
        case Level::eResource: return "resource";
        case Level::eCommand: return "command";
        case Level::eScene: return "scene";
        case Level::eTechnique: return "technique";
        }
        return "value";
    }

    namespace {
        /** A value's type as what it is made of, and how a person calls one. */
        enum class Made { eAny, eBool, eNumber, eVector, eMatrix, eText, eList, eEntities, eStruct, eBundle };
        Made MadeOf(const std::string_view type)
        {
            if (type == "bool") return Made::eBool;
            if (type == "number") return Made::eNumber;
            if (type == "vector") return Made::eVector;
            if (type == "matrix") return Made::eMatrix;
            if (type == "string" || type.starts_with("enum ")) return Made::eText;
            if (type == "list") return Made::eList;
            if (type == "entities") return Made::eEntities;
            if (type == "bundle") return Made::eBundle;
            if (type.starts_with("struct")) return Made::eStruct;
            return Made::eAny;
        }
        std::string Called(const Port& port)
        {
            if (port.kind == PortKind::eResource) return (std::string_view("AEIOU").contains(port.type.empty() ? 'x' : port.type[0]) ? "an " : "a ") + port.type;
            switch (MadeOf(port.type)) {
            case Made::eBool: return "true or false";
            case Made::eNumber: return "a number";
            case Made::eVector: return "a vector";
            case Made::eMatrix: return "a matrix";
            case Made::eText: return "a name";
            case Made::eList: return "a list";
            case Made::eEntities: return "entities";
            case Made::eStruct: return "a struct";
            case Made::eBundle: return "a Bundle";
            case Made::eAny: break;
            }
            return "a value";
        }
    }

    std::string Misfit(const Port& from, const Port& to)
    {
        const auto unfit = [&] { return std::format("it takes {}, and is given {}", Called(to), Called(from)); };
        // A loop's instances fill a buffer of each instance's, and nothing else.
        if (from.type == "Instances" || to.type == "Instances")
            return from.type == "Instances" && (to.type == "Buffer" || to.type == "Resource") ? std::string() : unfit();
        // What holds or hands on whatever it is given — a list, a Switch — takes a value as well as a resource, and gives either.
        if (from.type == "Anything" || to.type == "Anything") return {};
        if (from.kind != to.kind) return unfit();
        if (from.kind == PortKind::eResource)
            return from.type == to.type || from.type == "Resource" || to.type == "Resource" || (from.type == "ImageView" && to.type == "Image") ? std::string() : unfit();
        const Made gives = MadeOf(from.type), takes = MadeOf(to.type);
        if (gives == takes || gives == Made::eAny || takes == Made::eAny) return {};
        const auto numeric = [](const Made made) { return made == Made::eBool || made == Made::eNumber; };
        switch (takes) {
        case Made::eBool: case Made::eNumber: return numeric(gives) || gives == Made::eList ? std::string() : unfit();     // a list may be of one (a Slice)
        case Made::eVector: return numeric(gives) || gives == Made::eList ? std::string() : unfit();
        // (Many matrices one after another are numbers in a row, which a port calls a vector: the node counts them.)
        case Made::eMatrix: return gives == Made::eList || gives == Made::eVector ? std::string() : unfit();
        case Made::eList: return gives == Made::eVector || gives == Made::eMatrix ? std::string() : unfit();
        default: return unfit();
        }
    }

    const NodeType* FindType(const std::string_view name)
    {
        const auto& types = Catalog();
        const auto it = std::ranges::find(types, name, &NodeType::name);
        return it == types.end() ? nullptr : &*it;
    }

    Placement PlacementOf(const Port& port, const Node& node)
    {
        if (port.place == Placement::eWire) return Placement::eWire;
        const auto it = node.placed.find(port.name);
        if (it == node.placed.end()) return port.place;
        return it->second == "node" ? Placement::eNode : Placement::eInspector;
    }

    std::string StagesOf(const Node& node)
    {
        const auto it = node.inputs.find("stages");
        const std::string* stages = it == node.inputs.end() ? nullptr : it->second.value.String();
        return stages && *stages == "eMesh" ? "eMesh" : "eVertex";
    }

    std::vector<std::string> PartsOf(const NodeType& type, const std::string_view whole)
    {
        std::vector<std::string> parts;
        if (const auto port = std::ranges::find(type.inputs, whole, &Port::name); port == type.inputs.end() || port->editor != "vector") return parts;
        for (const char* axis : { ".x", ".y", ".z", ".w" }) {
            std::string name = std::string(whole) + axis;
            if (std::ranges::find(type.inputs, name, &Port::name) != type.inputs.end()) parts.push_back(std::move(name));
        }
        return parts;
    }

    std::vector<Port> PortsFor(const NodeType& type, const Node& node)
    {
        std::vector<Port> ports;
        const std::string stages = type.name == "GraphicsPipeline" ? StagesOf(node) : std::string();
        for (const auto& port : type.inputs)
            if (port.mode.empty() || port.mode == stages) ports.push_back(port);
        // A List of numbers or vectors has them typed on it, the next one free after the last; of anything, wired in.
        if (type.name == "List")
            if (const auto of = node.inputs.find("of"); of != node.inputs.end() && of->second.value.String())
                if (const Shape shape = ShapeNamed(*of->second.value.String()); shape.Known())
                    for (auto& port : ports) {
                        if (port.name != "item[]") continue;
                        port.kind = PortKind::eValue;
                        port.type = shape.components > 1 ? "vector" : shape.scalar == Scalar::eBool ? "bool" : "number";
                        port.doc = std::format("A {} in it: typed here, or wired.", *of->second.value.String());
                        port.shape = shape;
                        port.initial = Conform(Value(0), shape);
                        port.place = Placement::eNode;
                    }
        // A Bundle node has an input for each of its members' names.
        if (type.name == "Bundle")
            if (const auto names = node.inputs.find("names"); names != node.inputs.end() && names->second.value.Items())
                for (const auto& name : *names->second.value.Items())
                    if (name.String() && !name.String()->empty()) {
                        Port member { "field." + *name.String(), PortKind::eValue, "value", false, std::format("The member '{}': a value, or a wire.", *name.String()), nullptr };
                        member.optional = true;
                        member.place = Placement::eNode;
                        ports.push_back(std::move(member));
                    }
        return ports;
    }
}
