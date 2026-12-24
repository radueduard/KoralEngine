#pragma once

/**
 * @file model.h
 * @brief What a model file holds besides its meshes: the things in it and where each is, what each is made of, its
 *        lights and its cameras. What an importer reports, and what entities are made of.
 */

#include <cstdint>
#include <string>
#include <vector>

namespace kasset
{
    /**
     * @brief A material as the file reports it: described physically (a glTF, or any file that gives a metallic or a
     *        roughness), whose albedo, roughness and metallic are filled; or the classic way (an OBJ, an FBX's Phong),
     *        whose diffuse, specular and shininess are. What it is imported as is chosen by which (materials.h, ReportOf).
     */
    struct ModelMaterial {
        enum class Model { ePbr, eClassic };
        std::string name;
        Model model = Model::ePbr;
        float albedo[4] { 1.f, 1.f, 1.f, 1.f };     ///< In linear terms, as a file has it; a: how opaque.
        float emission[3] { 0.f, 0.f, 0.f };
        float roughness = 1.f, metallic = 0.f;
        float diffuse[4] { 1.f, 1.f, 1.f, 1.f };    ///< The classic ones, as the file has them; a: how opaque.
        float specular[3] { 0.f, 0.f, 0.f };
        float shininess = 0.f;                      ///< The Phong exponent.
        float alphaCutoff = 0.f;                    ///< Above 0: a texel less opaque than this is not drawn. 0: all of it is.
        bool blended = false;                       ///< Drawn over what is behind it by how opaque it is: glass, a decal.
        bool doubleSided = false;
        /// Its pictures, each by the name it is found by (`@...`); empty for one it has not. roughnessMap is glTF's
        /// metallic and roughness in one (g and b).
        std::string albedoMap, normalMap, roughnessMap, emissiveMap, occlusionMap;
        std::string specularMap, shininessMap, alphaMap;   ///< The classic ones'.
        float normalScale = 1.f;                    ///< How strongly the normal picture tilts the surface.
        float occlusionStrength = 1.f;              ///< How much of the occlusion picture is taken: 0 none, 1 all.
        float ior = 1.5f;                           ///< How strongly it bends light, and so how much it mirrors head on.
        float clearcoat = 0.f, clearcoatRoughness = 0.f;    ///< A thin clear layer over it: how much of one, and how rough.
        float transmission = 0.f;                   ///< How much of the light not mirrored goes through it: glass.
        /// How its pictures lie on it: a texture coordinate is scaled, turned (radians, as glTF's KHR_texture_transform
        /// does) and moved. One for all of them, the albedo's — or, with no albedo picture, the first's it has.
        float uvOffset[2] { 0.f, 0.f }, uvScale[2] { 1.f, 1.f }, uvRotation = 0.f;
        enum class Wrap { eRepeat, eMirror, eClamp };
        Wrap wrapU = Wrap::eRepeat, wrapV = Wrap::eRepeat;  ///< What is past a picture's edge.
    };

    struct ModelNode {
        std::string name;
        int parent = -1;                            ///< Among Model::nodes; -1 for the first, which is over all.
        float position[3] { 0.f, 0.f, 0.f }, rotation[3] { 0.f, 0.f, 0.f }, scale[3] { 1.f, 1.f, 1.f };   ///< Relative to its parent; rotation in degrees.
        struct Part {
            std::string mesh;                       ///< By the name it is found by: `@model.gltf#3`.
            int material = -1;                      ///< Among Model::materials.
            int skin = -1;                          ///< Among Model::skins: what bends it; -1 for none.
        };
        std::vector<Part> parts;                    ///< What it is drawn as: a mesh each, of one material.
    };

    struct ModelLight {
        enum class Kind { ePoint, eDirectional, eSpot } kind = Kind::ePoint;
        std::string name;
        float position[3] { 0.f, 0.f, 0.f }, direction[3] { 0.f, -1.f, 0.f }, color[3] { 1.f, 1.f, 1.f };
        float intensity = 1.f, range = 0.f, innerAngle = 0.f, outerAngle = 0.f;     ///< Angles in degrees.
        int node = -1;          ///< Among Model::nodes: the one it is on; -1 for none.
        bool atNode = false;    ///< At its node's origin, shining along its -Z: where it is and which way it faces are all its node's.
    };

    /** A camera of the file's, looking along its -Z with +Y up. Position, direction and up are where it is in the file's world. */
    struct ModelCamera {
        std::string name;
        float position[3] { 0.f, 0.f, 0.f }, direction[3] { 0.f, 0.f, -1.f }, up[3] { 0.f, 1.f, 0.f };
        bool orthographic = false;
        float fieldOfView = 60.f;           ///< Perspective: top to bottom, in degrees.
        float height = 2.f;                 ///< Orthographic: how much it sees, top to bottom.
        float aspect = 0.f;                 ///< Width over height; 0 for none given.
        float zNear = 0.1f, zFar = 0.f;     ///< zFar 0: no limit.
        int node = -1;                      ///< As ModelLight's.
        bool atNode = false;
    };

    /**
     * @brief What bends a mesh: the nodes it is bent by (its joints), each with the matrix that takes the mesh, as it is
     *        in the file, into the joint's own space as it was when it was bound. A vertex's JOINTS index this list.
     */
    struct ModelSkin {
        struct Joint {
            int node = -1;                          ///< Among Model::nodes.
            float inverseBind[16] {};               ///< Column-major.
        };
        std::vector<Joint> joints;
    };

    /**
     * @brief A clip: how nodes move over time. Each channel keys one node's position, rotation (a quaternion, xyzw) and
     *        scale, each at times of its own, in seconds from the clip's start; what a channel keys nothing of is left.
     */
    struct ModelAnimation {
        /// What is between two keys: a way straight from one to the next, the first of them held, or a curve by the tangents
        /// each has going in and coming out (a cubic Hermite spline's, a second long).
        enum class Interpolation : std::uint8_t { eLinear, eStep, eCubic };
        struct Channel {
            int node = -1;                          ///< Among Model::nodes.
            std::vector<float> positionTimes, positions;    ///< Three numbers a key.
            std::vector<float> rotationTimes, rotations;    ///< Four a key.
            std::vector<float> scaleTimes, scales;          ///< Three a key.
            Interpolation position = Interpolation::eLinear, rotation = Interpolation::eLinear, scale = Interpolation::eLinear;
            /// Only of an eCubic one: each key's going in and then coming out, of as many numbers each as the key.
            std::vector<float> positionTangents, rotationTangents, scaleTangents;
        };
        std::string name;
        float duration = 0.f;                       ///< In seconds.
        std::vector<Channel> channels;
    };

    /**
     * @brief A skeleton: the joints that move together, parents before their children. What bends any of the file's meshes,
     *        or — in a file that has only a clip, as a motion capture's — what the clip moves. A clip fits another
     *        file's skeleton when its joints are called what this one's are.
     */
    struct ModelSkeleton {
        std::string name;                           ///< Its first joint's.
        std::vector<int> joints;                    ///< Among Model::nodes.
    };

    struct Model {
        std::vector<ModelNode> nodes;               ///< Parents before their children.
        std::vector<ModelMaterial> materials;
        std::vector<ModelLight> lights;
        std::vector<ModelCamera> cameras;
        std::vector<ModelSkin> skins;
        std::vector<ModelAnimation> animations;
        std::vector<ModelSkeleton> skeletons;
        /// What the pictures in the file itself are called (kasset/packed.h): what a material names one by, after the file.
        std::vector<std::string> pictures;
        /// What the file calls each of its meshes, by its index among them: what a mesh is found by again when the file is
        /// read again with its meshes in another order.
        std::vector<std::string> meshNames;
        float boundsMin[3] { 0.f, 0.f, 0.f }, boundsMax[3] { 0.f, 0.f, 0.f };  ///< Of its meshes, as they are in the file.
        /// Every attribute any of its meshes has in the file, by semantic — read or left out (Graph::meshImports) —
        /// with how many numbers of what each is, in the order they are read.
        struct Attribute {
            std::string semantic;
            std::string type;       ///< "float" or "uint".
            std::uint32_t count = 0;
            bool read = true;       ///< Held: not left out.
            bool operator==(const Attribute&) const = default;
        };
        std::vector<Attribute> attributes;
    };
}
