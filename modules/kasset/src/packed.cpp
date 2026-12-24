#include <kasset/packed.h>

#include <kasset/meta.h>

#include <cctype>
#include <charconv>
#include <format>

namespace kasset
{
    namespace {
        constexpr std::string_view Producer = "packed@1";
        constexpr std::string_view Folder = "packed";

        Key KeyOf(const PackedPicture& picture)
        {
            Key key(Producer);
            key.AddFile(picture.model);
            key.Add(picture.name);
            return key;
        }
    }

    int PackedPicture::Index() const
    {
        int index = -1;
        const auto [end, failed] = std::from_chars(name.data(), name.data() + name.size(), index);
        return failed == std::errc {} && index >= 0 ? index : -1;
    }

    std::string PackedName(const std::size_t index, const std::string& called, const std::string& extension)
    {
        // Its own name, without the folders it was in and what it ended in where it was packed.
        std::string stem = called.substr(called.find_last_of("/\\") + 1);
        if (const auto dot = stem.rfind('.'); dot != std::string::npos) stem.resize(dot);
        std::string name;
        for (const char c : stem) {
            const auto letter = static_cast<unsigned char>(c);
            name += std::isalnum(letter) || c == '_' || c == '-' ? c : '_';
        }
        return std::format("{}{}{}.{}", index, name.empty() ? "" : "-", name, extension.empty() ? "bin" : extension);
    }

    std::optional<PackedPicture> PackedIn(const std::filesystem::path& file)
    {
        const std::filesystem::path model = file.parent_path();
        if (model.empty() || KindOfFile(model) != Kind::eModel) return std::nullopt;
        std::error_code failed;
        if (!std::filesystem::is_regular_file(model, failed)) return std::nullopt;     // a folder may be called what it likes
        return PackedPicture { model, file.filename().string() };
    }

    std::filesystem::path PackedPath(const Cache& cache, const PackedPicture& picture)
    {
        const Key key = KeyOf(picture);
        if (!key.Valid()) return {};
        return cache.PathOf(Folder, key, std::filesystem::path(picture.name).extension().string());
    }

    std::expected<void, std::string> PutPacked(const Cache& cache, const PackedPicture& picture, const std::span<const std::byte> bytes)
    {
        const Key key = KeyOf(picture);
        if (!key.Valid()) return std::unexpected(std::format("'{}' cannot be read", picture.model.generic_string()));
        auto put = cache.Write(Folder, key, std::filesystem::path(picture.name).extension().string(), bytes);
        if (!put) return std::unexpected(std::move(put.error()));
        return {};
    }

    Cache PackedWithoutProject()
    {
        std::error_code failed;
        return Cache(std::filesystem::temp_directory_path(failed) / "koral-cache");
    }
}
