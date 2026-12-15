// Sandbox: the interactive test-bed. For now (Phase 0.2) it only exercises the
// core library; the SDL3 window and main loop arrive in Phase 0.4–0.5.

#include <plato/core/id.hpp>
#include <plato/core/log.hpp>
#include <plato/core/math.hpp>
#include <plato/core/time.hpp>
#include <plato/core/units.hpp>
#include <plato/core/version.hpp>

int main() {
    using namespace plato::literals;

    plato::log::add_console_sink();
    const plato::Stopwatch startup;

    PLATO_LOG_INFO("Plato Engine {} sandbox", plato::version_string);
    PLATO_LOG_INFO("Session {}", plato::Uuid::generate());

    // Pillar 3, precision by layer: an object 25 cm from a camera, 1 AU from the origin.
    const plato::dvec3 camera{1.0_AU, 0.0, 0.0};
    const plato::dvec3 object{1.0_AU + 0.25, 0.0, 0.0};

    const float naive = static_cast<float>(object.x) - static_cast<float>(camera.x);
    const plato::vec3 relative = plato::to_camera_relative(object, camera);

    PLATO_LOG_INFO("Object offset at 1 AU: float-absolute {:.4f} m, camera-relative {:.4f} m",
                   naive, relative.x);

    PLATO_LOG_INFO("Asset id for 'body.earth': {}", "body.earth"_id);
    PLATO_LOG_DEBUG("Startup took {:.3f} ms", startup.elapsed_seconds() * 1000.0);
    return 0;
}
