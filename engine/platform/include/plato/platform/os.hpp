// Operating-system services: where the program lives, and running other programs.
#pragma once

#include <plato/core/result.hpp>

#include <filesystem>
#include <span>
#include <string>

namespace plato {

/// The directory holding the running executable. Assets and compiled shaders are found
/// relative to it, not to the working directory.
[[nodiscard]] std::filesystem::path executable_directory();

struct ProcessResult {
    int exit_code = 0;
    std::string output; ///< stdout and stderr, interleaved as the program wrote them
};

/// Run a program to completion and capture its output. `args[0]` is the program
/// (a path, or a name looked up on PATH). Blocks until it exits.
/// Fails only if the program could not be started; a non-zero exit code is a result.
[[nodiscard]] Result<ProcessResult> run_process(std::span<const std::string> args);

} // namespace plato
