// Test shader that declares a descriptor, which rhi::ComputePipeline does not take
// (rhi/test_compute_pipeline.cpp).
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> bound;

[shader("compute")]
[numthreads(1, 1, 1)]
void bound_main(uint3 id : SV_DispatchThreadID) {
    bound[id.x] = 1;
}
