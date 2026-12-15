#include <plato/core/file.hpp>
#include <plato/core/id.hpp>

#include <doctest/doctest.h>

#include <array>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

// A unique temporary directory, removed when the test ends.
class TempDir {
public:
    TempDir()
        : path_(fs::temp_directory_path() / ("plato_test_" + plato::Uuid::generate().to_string())) {
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    [[nodiscard]] const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

} // namespace

TEST_CASE("text files round trip") {
    const TempDir dir;
    const fs::path file = dir.path() / "scenario.json";

    REQUIRE(plato::files::write_text(file, R"({ "id": "scn.test" })").has_value());
    const auto text = plato::files::read_text(file);
    REQUIRE(text.has_value());
    CHECK(*text == R"({ "id": "scn.test" })");
}

TEST_CASE("writes replace existing files and leave no temporary file") {
    const TempDir dir;
    const fs::path file = dir.path() / "save.txt";

    REQUIRE(plato::files::write_text(file, "first version, longer").has_value());
    REQUIRE(plato::files::write_text(file, "second").has_value());

    CHECK(plato::files::read_text(file).value() == "second");
    CHECK_FALSE(fs::exists(dir.path() / "save.txt.tmp"));
}

TEST_CASE("binary files round trip, including empty files") {
    const TempDir dir;
    const fs::path file = dir.path() / "mesh.bin";

    const std::array<std::byte, 4> data{std::byte{0x00}, std::byte{0xFF}, std::byte{0x0A},
                                        std::byte{0x0D}};
    REQUIRE(plato::files::write_bytes(file, data).has_value());
    const auto read = plato::files::read_bytes(file);
    REQUIRE(read.has_value());
    CHECK(read->size() == 4);
    CHECK((*read)[1] == std::byte{0xFF});
    CHECK((*read)[3] == std::byte{0x0D}); // no newline translation

    REQUIRE(plato::files::write_bytes(file, {}).has_value());
    CHECK(plato::files::read_bytes(file).value().empty());
}

TEST_CASE("missing files and directories report NotFound") {
    const TempDir dir;
    const auto read = plato::files::read_text(dir.path() / "missing.json");
    REQUIRE_FALSE(read.has_value());
    CHECK(read.error().code == plato::ErrorCode::NotFound);

    const auto write = plato::files::write_text(dir.path() / "no_such_dir" / "file.txt", "x");
    REQUIRE_FALSE(write.has_value());
    CHECK(write.error().code == plato::ErrorCode::NotFound);
}
