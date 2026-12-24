#include <kgraph/animation.h>

#include <algorithm>
#include <charconv>
#include <format>
#include <cmath>
#include <optional>
#include <unordered_map>

namespace kgraph
{
    int ClipOf(const Model& model, const std::string_view name)
    {
        if (model.animations.empty()) return -1;
        if (name.empty()) return 0;
        for (std::size_t i = 0; i < model.animations.size(); ++i)
            if (model.animations[i].name == name) return static_cast<int>(i);
        if (name.starts_with('#')) {
            int n = -1;
            const std::size_t number = name.starts_with("#clip:") ? 6 : 1;
            const auto [end, failed] = std::from_chars(name.data() + number, name.data() + name.size(), n);
            if (failed == std::errc {} && end == name.data() + name.size() && n >= 0 && n < static_cast<int>(model.animations.size())) return n;
        }
        return -1;
    }

    std::shared_ptr<const PlayedClip> FindClip(const std::shared_ptr<const Model>& onto, const std::string& name, const ModelSource& models, std::shared_ptr<const PlayedClip> known)
    {
        std::shared_ptr<const Model> from = onto;
        std::string clip = name;
        if (name.starts_with('@')) {
            const auto hash = name.rfind('#');
            from = models(name.substr(0, hash));
            if (!from) return nullptr;
            clip = hash == std::string::npos ? std::string() : name.substr(hash);
        }
        if (known && known->name == name && known->onto == onto && known->from == from) return known;
        auto found = std::make_shared<PlayedClip>(PlayedClip { name, onto, from, nullptr });
        int index = ClipOf(*from, clip);
        if (index < 0 && name.starts_with('@') && clip.size() > 1) index = ClipOf(*from, std::string_view(clip).substr(1));     // by its name, after the file's
        if (index < 0) return found;
        const std::shared_ptr<const ModelAnimation> own(from, &from->animations[static_cast<std::size_t>(index)]);
        if (from == onto) { found->clip = own; return found; }
        // Another file's: each channel moves the node of this one that is called what its own is, the first so called.
        std::unordered_map<std::string_view, int> called;
        for (std::size_t i = 0; i < onto->nodes.size(); ++i) called.try_emplace(onto->nodes[i].name, static_cast<int>(i));
        auto moved = std::make_shared<ModelAnimation>(ModelAnimation { .name = own->name, .duration = own->duration });
        for (const auto& channel : own->channels) {
            if (channel.node < 0 || static_cast<std::size_t>(channel.node) >= from->nodes.size()) continue;
            const auto at = called.find(from->nodes[static_cast<std::size_t>(channel.node)].name);
            if (at == called.end()) continue;
            moved->channels.push_back(channel);
            moved->channels.back().node = at->second;
        }
        found->clip = std::move(moved);
        return found;
    }

    std::shared_ptr<NodeEntities> FindNodes(const kecs::World& world, const kecs::Entity root, const Model& model, std::shared_ptr<NodeEntities> known)
    {
        const auto still = [&](const NodeEntities& found) {
            if (found.root != root || found.nodes.size() != model.nodes.size()) return false;
            for (std::size_t i = 0; i < found.nodes.size(); ++i) {
                const kecs::Entity entity = found.nodes[i];
                if (entity.IsNull()) continue;
                if (!world.Alive(entity)) return false;
                const int parent = model.nodes[i].parent;
                const kecs::Entity above = parent >= 0 ? found.nodes[static_cast<std::size_t>(parent)] : root;
                if (world.ParentOf(entity) != above) return false;
            }
            return true;
        };
        if (known && still(*known)) return known;
        auto found = std::make_shared<NodeEntities>();
        found->root = root;
        found->nodes.assign(model.nodes.size(), kecs::NullEntity);
        // Parents come before their children: each is the child of its parent's entity so called — the first not taken
        // already, as two of one name are made one after the other.
        std::vector<kecs::Entity> taken;
        for (std::size_t i = 0; i < model.nodes.size(); ++i) {
            const ModelNode& node = model.nodes[i];
            const kecs::Entity above = node.parent >= 0 ? found->nodes[static_cast<std::size_t>(node.parent)] : root;
            if (above.IsNull()) continue;
            const std::string name = node.name.empty() ? std::format("Node {}", i) : node.name;
            for (const kecs::Entity child : world.ChildrenOf(above))
                if (world.NameOf(child) == name && !std::ranges::contains(taken, child)) {
                    found->nodes[i] = child;
                    taken.push_back(child);
                    break;
                }
        }
        return found;
    }

    namespace {
        struct Pose {
            kecs::Vec3 position;
            kecs::Quat rotation;
            kecs::Vec3 scale { 1.f, 1.f, 1.f };
            bool moved = false;     // a clip keys some of it
        };

        /** Where in @p times @p t falls: the key before it, the one after, and how far between. */
        struct Between { std::size_t a = 0, b = 0; float f = 0.f, span = 0.f; };
        Between Find(const std::vector<float>& times, const float t)
        {
            if (times.size() < 2 || t <= times.front()) return {};
            if (t >= times.back()) return { times.size() - 1, times.size() - 1, 0.f };
            const auto after = static_cast<std::size_t>(std::ranges::upper_bound(times, t) - times.begin());
            const std::size_t before = after - 1;
            const float span = times[after] - times[before];
            return { before, after, span > 0.f ? (t - times[before]) / span : 0.f, span };
        }

        using Interpolation = ModelAnimation::Interpolation;

        /** Number @p c of a key's @p n, on the curve between two keys: by the way it goes out of the one and into the other. */
        float Curve(const std::vector<float>& values, const std::vector<float>& tangents, const Between& at, const std::size_t n, const std::size_t c)
        {
            const float f = at.f, f2 = f * f, f3 = f2 * f;
            const float out = tangents[(at.a * 2 + 1) * n + c] * at.span, in = tangents[at.b * 2 * n + c] * at.span;
            return (2.f * f3 - 3.f * f2 + 1.f) * values[at.a * n + c] + (f3 - 2.f * f2 + f) * out + (3.f * f2 - 2.f * f3) * values[at.b * n + c] + (f3 - f2) * in;
        }

        kecs::Vec3 Lerp(const kecs::Vec3& a, const kecs::Vec3& b, const float f) { return { a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f }; }

        kecs::Quat Slerp(const kecs::Quat& a, kecs::Quat b, const float f)
        {
            float cosine = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
            if (cosine < 0.f) { cosine = -cosine; b = { -b.x, -b.y, -b.z, -b.w }; }    // the shorter way round
            float wa = 1.f - f, wb = f;
            if (cosine < 0.9995f) {
                const float angle = std::acos(cosine), sine = std::sin(angle);
                wa = std::sin((1.f - f) * angle) / sine;
                wb = std::sin(f * angle) / sine;
            }
            return kecs::Normalize({ a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb });
        }

        kecs::Vec3 Three(const std::vector<float>& values, const std::size_t key) { return { values[key * 3], values[key * 3 + 1], values[key * 3 + 2] }; }
        kecs::Quat Four(const std::vector<float>& values, const std::size_t key) { return { values[key * 4], values[key * 4 + 1], values[key * 4 + 2], values[key * 4 + 3] }; }

        /** Each node as it stands before any clip: as the model has it. */
        std::vector<Pose> Rest(const Model& model)
        {
            std::vector<Pose> rest(model.nodes.size());
            for (std::size_t i = 0; i < model.nodes.size(); ++i) {
                const ModelNode& node = model.nodes[i];
                rest[i].position = { node.position[0], node.position[1], node.position[2] };
                rest[i].rotation = kecs::ToQuat({ node.rotation[0], node.rotation[1], node.rotation[2] });
                rest[i].scale = { node.scale[0], node.scale[1], node.scale[2] };
            }
            return rest;
        }

        /** @p clip at @p t seconds, over @p pose: what it keys of each node, the rest as it was. */
        void Sample(const ModelAnimation& clip, const float t, std::vector<Pose>& pose)
        {
            for (const auto& channel : clip.channels) {
                if (channel.node < 0 || static_cast<std::size_t>(channel.node) >= pose.size()) continue;
                Pose& node = pose[static_cast<std::size_t>(channel.node)];
                node.moved = true;
                // Of @p n numbers a key: how it is between two of them, a curve only where every key has its tangents.
                const auto how = [](const Interpolation asked, const std::vector<float>& times, const std::vector<float>& tangents, const std::size_t n) {
                    return asked == Interpolation::eCubic && tangents.size() < times.size() * 2 * n ? Interpolation::eLinear : asked;
                };
                const auto three = [&](const std::vector<float>& times, const std::vector<float>& values, const std::vector<float>& tangents, const Interpolation asked, kecs::Vec3& to) {
                    if (times.empty() || values.size() < times.size() * 3) return;
                    const Between at = Find(times, t);
                    switch (how(asked, times, tangents, 3)) {
                    case Interpolation::eStep: to = Three(values, at.f < 1.f ? at.a : at.b); break;
                    case Interpolation::eCubic: to = { Curve(values, tangents, at, 3, 0), Curve(values, tangents, at, 3, 1), Curve(values, tangents, at, 3, 2) }; break;
                    case Interpolation::eLinear: to = Lerp(Three(values, at.a), Three(values, at.b), at.f); break;
                    }
                };
                three(channel.positionTimes, channel.positions, channel.positionTangents, channel.position, node.position);
                three(channel.scaleTimes, channel.scales, channel.scaleTangents, channel.scale, node.scale);
                if (channel.rotationTimes.empty() || channel.rotations.size() < channel.rotationTimes.size() * 4) continue;
                const Between at = Find(channel.rotationTimes, t);
                switch (how(channel.rotation, channel.rotationTimes, channel.rotationTangents, 4)) {
                case Interpolation::eStep: node.rotation = Four(channel.rotations, at.f < 1.f ? at.a : at.b); break;
                case Interpolation::eCubic:
                    node.rotation = kecs::Normalize({ Curve(channel.rotations, channel.rotationTangents, at, 4, 0), Curve(channel.rotations, channel.rotationTangents, at, 4, 1),
                                                      Curve(channel.rotations, channel.rotationTangents, at, 4, 2), Curve(channel.rotations, channel.rotationTangents, at, 4, 3) });
                    break;
                case Interpolation::eLinear: node.rotation = Slerp(Four(channel.rotations, at.a), Four(channel.rotations, at.b), at.f); break;
                }
            }
        }

        /** Whether two names are of one clip: `bend`, and `#0` when it is the first. */
        bool SameClip(const PlayedClip& a, const PlayedClip& b)
        {
            if (a.name == b.name) return true;
            return a.onto == b.onto && a.from == b.from && a.from == a.onto && a.clip == b.clip;
        }

        /** Where a clip of @p length is @p t seconds in, played on by @p step: round again, or held at its end. */
        float Advance(const float t, const float step, const float length, const bool loop)
        {
            const float next = t + step;
            if (length <= 0.f) return 0.f;
            if (loop) { const float in = std::fmod(next, length); return in < 0.f ? in + length : in; }
            return std::clamp(next, 0.f, length);
        }
    }

    void Animate(kecs::World& world, const ModelSource& models, const float delta)
    {
        world.Query<kecs::Mut<Animator>>().Each([&](const kecs::Entity entity, const kecs::Mut<Animator> mut) {
            Animator& animator = mut.Write();
            if (animator.model.empty()) return;
            const auto model = models(animator.model);
            if (!model) return;
            const bool another = !animator.started || animator.shown != animator.clip;
            // Of a file that is still read: what is played goes on until it is.
            auto found = FindClip(model, animator.clip, models, another ? nullptr : animator.playing);
            if (!found && animator.started) found = FindClip(model, animator.shown, models, animator.playing);
            if (!found || !found->clip) return;
            const ModelAnimation& playing = *found->clip;
            animator.length = playing.duration;
            // Another clip than the one shown: from its start, faded into from the one before.
            if (!animator.started || animator.shown != found->name) {
                animator.before = animator.started && animator.playing && animator.playing->clip && !SameClip(*animator.playing, *found) ? animator.playing : nullptr;
                animator.fromTime = animator.time;
                animator.fadeFor = animator.fading = animator.before ? std::max(animator.fade, 0.f) : 0.f;
                if (animator.started) animator.time = 0.f;
                animator.shown = found->name;
                animator.started = true;
            }
            animator.playing = found;
            const float step = animator.paused ? 0.f : delta * animator.speed;
            animator.time = Advance(animator.time, step, playing.duration, animator.loop);

            animator.found = FindNodes(world, entity, *model, std::move(animator.found));
            std::vector<Pose> pose = Rest(*model);
            Sample(playing, animator.time, pose);
            // A fade goes on with time, played or paused: how far into it this frame is, once it has gone on.
            if (animator.fading > 0.f) animator.fading = std::max(animator.fading - std::max(std::abs(step), delta), 0.f);
            if (animator.fading > 0.f && animator.before) animator.before = FindClip(model, animator.before->name, models, animator.before);
            if (animator.fading > 0.f && animator.before && animator.before->clip) {
                const ModelAnimation& before = *animator.before->clip;
                animator.fromTime = Advance(animator.fromTime, step, before.duration, animator.loop);
                std::vector<Pose> was = Rest(*model);
                Sample(before, animator.fromTime, was);
                const float into = animator.fadeFor > 0.f ? 1.f - animator.fading / animator.fadeFor : 1.f;
                for (std::size_t i = 0; i < pose.size(); ++i) {
                    if (!pose[i].moved && !was[i].moved) continue;
                    pose[i].position = Lerp(was[i].position, pose[i].position, into);
                    pose[i].rotation = Slerp(was[i].rotation, pose[i].rotation, into);
                    pose[i].scale = Lerp(was[i].scale, pose[i].scale, into);
                    pose[i].moved = true;
                }
            }
            for (std::size_t i = 0; i < pose.size(); ++i) {
                const kecs::Entity node = animator.found->nodes[i];
                if (!pose[i].moved || node.IsNull()) continue;
                world.SetPosition(node, pose[i].position);
                world.SetOrientation(node, pose[i].rotation);
                world.SetScale(node, pose[i].scale);
            }
        });
    }

    bool JointMatrices(const kecs::World& world, const kecs::Entity skinned, const Skin& skin, const Model& model, std::vector<kecs::Mat4>& out)
    {
        if (skin.skin < 0 || static_cast<std::size_t>(skin.skin) >= model.skins.size() || skin.root.IsNull() || !world.Alive(skin.root)) return false;
        skin.found = FindNodes(world, skin.root, model, std::move(skin.found));
        const ModelSkin& of = model.skins[static_cast<std::size_t>(skin.skin)];
        const kecs::Mat4 into = kecs::Inverse(world.WorldMatrix(skinned));
        for (const auto& joint : of.joints) {
            kecs::Mat4 bind;
            std::copy(std::begin(joint.inverseBind), std::end(joint.inverseBind), bind.m.begin());
            const kecs::Entity node = joint.node >= 0 && static_cast<std::size_t>(joint.node) < skin.found->nodes.size() ? skin.found->nodes[static_cast<std::size_t>(joint.node)] : kecs::NullEntity;
            // A joint not found is where it was bound: the mesh as it is.
            out.push_back(node.IsNull() ? kecs::Mat4 {} : into * world.WorldMatrix(node) * bind);
        }
        return true;
    }
}
