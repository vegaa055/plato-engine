#include <plato/platform/os.hpp>

#include <SDL3/SDL.h>

#include <vector>

namespace plato {

std::filesystem::path executable_directory() {
    // SDL caches the answer and owns the string. Works before SDL_Init.
    const char* base = SDL_GetBasePath();
    if (base == nullptr) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(reinterpret_cast<const char8_t*>(base));
}

Result<ProcessResult> run_process(std::span<const std::string> args) {
    if (args.empty()) {
        return fail(ErrorCode::InvalidArgument, "run_process needs at least the program name");
    }
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);

    const SDL_PropertiesID properties = SDL_CreateProperties();
    SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(properties, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* process = SDL_CreateProcessWithProperties(properties);
    SDL_DestroyProperties(properties);
    if (process == nullptr) {
        return fail(ErrorCode::NotFound, "could not start '{}': {}", args[0], SDL_GetError());
    }

    // Reads until the program closes its output, then waits for it to exit.
    std::size_t size = 0;
    int exit_code = -1;
    void* data = SDL_ReadProcess(process, &size, &exit_code);
    ProcessResult result{.exit_code = exit_code, .output = {}};
    if (data != nullptr) {
        result.output.assign(static_cast<const char*>(data), size);
        SDL_free(data);
    }
    SDL_DestroyProcess(process);
    return result;
}

} // namespace plato
