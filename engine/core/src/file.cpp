#include <plato/core/file.hpp>
#include <plato/core/types.hpp>

#include <fstream>
#include <ios>
#include <system_error>

namespace plato::files {
namespace {

namespace fs = std::filesystem;

Error open_error(const fs::path& path, std::string_view action) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return {ErrorCode::NotFound,
                std::format("{} '{}': file does not exist", action, path.string())};
    }
    return {ErrorCode::IoError, std::format("{} '{}': could not open file", action, path.string())};
}

template <class Buffer>
Result<Buffer> read_all(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return std::unexpected(open_error(path, "read"));
    }
    const std::streamoff size = in.tellg();
    if (size < 0) {
        return fail(ErrorCode::IoError, "read '{}': could not determine file size", path.string());
    }
    Buffer buffer(static_cast<usize>(size), typename Buffer::value_type{});
    in.seekg(0, std::ios::beg);
    if (size > 0) {
        in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(size));
    }
    if (!in) {
        return fail(ErrorCode::IoError, "read '{}': read failed", path.string());
    }
    return buffer;
}

Result<> write_atomic(const fs::path& path, const char* data, usize size) {
    fs::path temp = path;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            std::error_code ec;
            const bool parent_exists =
                !path.has_parent_path() || fs::exists(path.parent_path(), ec);
            return fail(parent_exists ? ErrorCode::IoError : ErrorCode::NotFound,
                        "write '{}': could not open {}", path.string(),
                        parent_exists ? "temporary file" : "file (parent directory missing)");
        }
        out.write(data, static_cast<std::streamsize>(size));
        out.flush();
        if (!out) {
            out.close();
            std::error_code ec;
            fs::remove(temp, ec);
            return fail(ErrorCode::IoError, "write '{}': write failed", path.string());
        }
    }

    std::error_code ec;
    fs::rename(temp, path, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        return fail(ErrorCode::IoError, "write '{}': could not replace file: {}", path.string(),
                    ec.message());
    }
    return {};
}

} // namespace

Result<std::string> read_text(const std::filesystem::path& path) {
    return read_all<std::string>(path);
}

Result<std::vector<std::byte>> read_bytes(const std::filesystem::path& path) {
    return read_all<std::vector<std::byte>>(path);
}

Result<> write_text(const std::filesystem::path& path, std::string_view text) {
    return write_atomic(path, text.data(), text.size());
}

Result<> write_bytes(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    return write_atomic(path, reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

} // namespace plato::files
