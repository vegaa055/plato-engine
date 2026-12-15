#include <plato/platform/os.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <vector>

using namespace plato;

TEST_CASE("the executable directory is where the test runs from") {
    const std::filesystem::path dir = executable_directory();
    CHECK(std::filesystem::is_directory(dir));
    const bool found = std::filesystem::exists(dir / "plato_platform_tests.exe") ||
                       std::filesystem::exists(dir / "plato_platform_tests");
    CHECK(found);
}

TEST_CASE("run_process captures output and exit codes") {
    // CMake is always there when the tests were built, on every platform.
    const std::vector<std::string> echo = {PLATO_CMAKE_COMMAND, "-E", "echo", "hello plato"};
    auto ran = run_process(echo);
    REQUIRE(ran.has_value());
    CHECK(ran->exit_code == 0);
    CHECK(ran->output.find("hello plato") != std::string::npos);

    const std::vector<std::string> fails = {PLATO_CMAKE_COMMAND, "-E", "false"};
    auto failed = run_process(fails);
    REQUIRE(failed.has_value()); // it ran; it just returned non-zero
    CHECK(failed->exit_code != 0);

    const std::vector<std::string> missing = {"plato-no-such-program-xyz"};
    CHECK_FALSE(run_process(missing).has_value());
    CHECK_FALSE(run_process({}).has_value());
}
