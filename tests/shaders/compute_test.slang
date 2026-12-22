// Test shader for compute pipelines (rhi/test_compute_pipeline.cpp).

struct FillConstants {
    uint* values;
    uint count;
    uint first;
};
[[vk::push_constant]] FillConstants constants;

[shader("compute")]
[numthreads(64, 1, 1)]
void fill_main(uint3 id : SV_DispatchThreadID) {
    if (id.x < constants.count) {
        constants.values[id.x] = constants.first + 3 * id.x;
    }
}
