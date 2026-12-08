#include "nova/renderer/whitewater_gpu.hpp"

#include <cstdio>
#include <cstdlib>

#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            std::exit(1);                                                     \
        }                                                                     \
    } while (0)

int main() {
    nova::physics::WhitewaterParams p{};
    p.capacity = nova::renderer::kWhitewaterDefaultCapacity;
    const auto plan = nova::renderer::build_whitewater_plan(p, 1000u, 1.0f / 60.0f, 0.0f, 1.25f, 42u);
    CHECK(plan.valid);
    CHECK(plan.emit_groups == 16u);
    CHECK(plan.step_groups == 4096u);
    CHECK(plan.uniform.dims[0] == 262144u);
    CHECK(plan.uniform.dims[1] == 1000u);
    CHECK(!nova::renderer::build_whitewater_plan(p, 100u, 0.0f, 0.0f, 0.0f, 0u).valid);
    std::printf("whitewater_gpu_tests: ok\n");
    return 0;
}
