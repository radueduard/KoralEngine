#pragma once

/**
 * @file packed.h
 * @brief The pictures packed in a model's file — a .glb's, an .fbx's, a .usdz's. Each is named as if the model were a
 *        folder: `models/fox.glb/2-Skin.png` is the third picture in `models/fox.glb`. What reads a picture reads it
 *        from the cache, where it is put by what the model holds: a model written again has others, and a cache deleted
 *        has them again once the model is read.
 */

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

#include "cache.h"

namespace kasset
{
    struct PackedPicture {
        std::filesystem::path model;    ///< The file it is in.
        std::string name;               ///< What it is called there: `2-Skin.png`, its number first.
        [[nodiscard]] int Index() const;    ///< That number; -1 for a name with none.
    };
    /** @brief What the @p index -th picture of a file is called, of what the file calls it and what it ends in: `2-Skin.png`. */
    [[nodiscard]] std::string PackedName(std::size_t index, const std::string& called, const std::string& extension);
    /** @brief The packed picture @p file names; nothing for a file that is in a folder, as most are. */
    [[nodiscard]] std::optional<PackedPicture> PackedIn(const std::filesystem::path& file);
    /** @brief Where @p picture is in @p cache, whether it is there yet or not. Empty when its model cannot be read. */
    [[nodiscard]] std::filesystem::path PackedPath(const Cache& cache, const PackedPicture& picture);
    /** @brief Puts @p picture 's file, @p bytes, where PackedPath says. */
    [[nodiscard]] std::expected<void, std::string> PutPacked(const Cache& cache, const PackedPicture& picture, std::span<const std::byte> bytes);
    /** @brief The cache packed pictures are put in where there is no project to keep them: this machine's temporary files. */
    [[nodiscard]] Cache PackedWithoutProject();
}
