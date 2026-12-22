#include <plato/astro/ephemeris.hpp>
#include <plato/core/celestial_axes.hpp>

#include <array>
#include <mutex>
#include <string>
#include <utility>

#include <SpiceUsr.h>

namespace plato::astro {
namespace {

/// CSPICE is one set of globals: every call into it holds this.
std::mutex& spice_mutex() {
    static std::mutex mutex;
    return mutex;
}
// Guarded by spice_mutex().
bool spice_in_use = false;
SpiceInt planets_handle = 0;

constexpr std::array text_kernels{"pck00011.tpc", "gm_de440.tpc"};
constexpr const char* planets_kernel = "de440s.bsp";

/// The error CSPICE has signalled, if any, and clears it.
Result<> spice_result() {
    if (failed_c() == SPICEFALSE) {
        return {};
    }
    std::array<SpiceChar, 1841> message{}; // its longest, and a 0
    getmsg_c("LONG", static_cast<SpiceInt>(message.size()), message.data());
    reset_c();
    return fail(ErrorCode::InvalidData, "SPICE: {}", message.data());
}

Result<SpiceInt> id_of(std::string_view body) {
    SpiceInt id = 0;
    SpiceBoolean found = SPICEFALSE;
    bodn2c_c(std::string(body).c_str(), &id, &found);
    if (auto good = spice_result(); !good) {
        return std::unexpected(std::move(good.error()));
    }
    if (found == SPICEFALSE) {
        return fail(ErrorCode::NotFound,
                    "no body named '{}' (Sun, Earth, Moon, Mars, "
                    "\"solar system barycenter\", ...)",
                    body);
    }
    return id;
}

/// The point the ephemeris has for a body: from Mars (499) on, the barycentre (4).
constexpr SpiceInt tracked(SpiceInt id) noexcept {
    return id >= 499 && id <= 999 && id % 100 == 99 ? id / 100 : id;
}

} // namespace

Result<Ephemeris> Ephemeris::open(const std::filesystem::path& folder) {
    const std::scoped_lock lock(spice_mutex());
    if (spice_in_use) {
        return fail(ErrorCode::AlreadyExists, "an ephemeris is open already");
    }
    // Report errors to us; never print, never exit the program.
    std::array<SpiceChar, 7> action{"RETURN"};
    std::array<SpiceChar, 5> nothing{"NONE"};
    erract_c("SET", 0, action.data());
    errprt_c("SET", 0, nothing.data());
    const auto path_of = [&folder](const char* name) -> Result<std::string> {
        const std::filesystem::path path = folder / name;
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) {
            return fail(ErrorCode::NotFound,
                        "{}: no such file (the build fetches the planets' data; see "
                        "cmake/PlatoAstronomy.cmake)",
                        path.string());
        }
        return path.string();
    };
    const auto load = [&]() -> Result<> {
        for (const char* name : text_kernels) {
            auto path = path_of(name);
            if (!path) {
                return std::unexpected(std::move(path.error()));
            }
            ldpool_c(path->c_str());
        }
        auto path = path_of(planets_kernel);
        if (!path) {
            return std::unexpected(std::move(path.error()));
        }
        SpiceInt handle = 0;
        spklef_c(path->c_str(), &handle);
        if (auto good = spice_result(); !good) {
            return good;
        }
        planets_handle = handle;
        return {};
    };
    if (auto loaded = load(); !loaded) {
        clpool_c();
        reset_c();
        return std::unexpected(std::move(loaded.error()));
    }
    spice_in_use = true;
    Ephemeris ephemeris;
    ephemeris.open_ = true;
    return ephemeris;
}

Ephemeris::Ephemeris(Ephemeris&& other) noexcept
    : open_(std::exchange(other.open_, false)) {}

Ephemeris::~Ephemeris() {
    if (open_) {
        const std::scoped_lock lock(spice_mutex());
        spkuef_c(planets_handle);
        clpool_c();
        reset_c();
        spice_in_use = false;
    }
}

Result<sim::StateVector> Ephemeris::state(std::string_view body, std::string_view from,
                                          f64 tdb) const {
    const std::scoped_lock lock(spice_mutex());
    const auto target = id_of(body);
    if (!target) {
        return std::unexpected(target.error());
    }
    const auto observer = id_of(from);
    if (!observer) {
        return std::unexpected(observer.error());
    }
    std::array<SpiceDouble, 6> state{}; // km, km/s
    SpiceDouble light_time = 0.0;
    spkgeo_c(tracked(*target), tdb, "ECLIPJ2000", tracked(*observer), state.data(), &light_time);
    if (auto good = spice_result(); !good) {
        return fail(good.error().code, "{} from {}: {}", body, from, good.error().message);
    }
    return sim::StateVector{.position = 1000.0 * from_z_up(dvec3(state[0], state[1], state[2])),
                            .velocity = 1000.0 * from_z_up(dvec3(state[3], state[4], state[5]))};
}

Result<Spin> Ephemeris::spin(std::string_view body, f64 tdb) const {
    const std::scoped_lock lock(spice_mutex());
    const auto id = id_of(body);
    if (!id) {
        return std::unexpected(id.error());
    }
    SpiceDouble to_body[6][6]; // states in ECLIPJ2000 to states in the body's axes
    SpiceDouble rotation[3][3];
    SpiceDouble turning[3]; // of the body's axes, in ECLIPJ2000
    tisbod_c("ECLIPJ2000", *id, tdb, to_body);
    if (auto good = spice_result(); !good) {
        return fail(good.error().code, "{}'s rotation: {}", body, good.error().message);
    }
    xf2rav_c(to_body, rotation, turning);
    // The rows of `rotation` are the body's axes in ECLIPJ2000. Its x, y and z axes are the
    // engine's x, -z and y.
    const auto axis = [&rotation](usize row) {
        return from_z_up(dvec3(rotation[row][0], rotation[row][1], rotation[row][2]));
    };
    return Spin{.orientation = glm::normalize(glm::quat_cast(dmat3(axis(0), axis(2), -axis(1)))),
                .angular_velocity = from_z_up(dvec3(turning[0], turning[1], turning[2]))};
}

Result<f64> Ephemeris::gm(std::string_view body) const {
    const std::scoped_lock lock(spice_mutex());
    const auto id = id_of(body);
    if (!id) {
        return std::unexpected(id.error());
    }
    SpiceInt count = 0;
    SpiceDouble gm = 0.0; // km^3/s^2
    bodvcd_c(tracked(*id), "GM", 1, &count, &gm);
    if (auto good = spice_result(); !good) {
        return fail(good.error().code, "{}'s gm: {}", body, good.error().message);
    }
    return gm * 1e9;
}

} // namespace plato::astro
