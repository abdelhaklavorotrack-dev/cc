// Runner for openpbr_bsdf_tests.slang, compiled to C++ by slangc at build time (see engine/renderer/CMakeLists.txt).
// Exit code != 0 on failure.
#include <cmath>
#include <cstdio>
#include <initializer_list>

extern "C" float opbr_test_furnace(int preset, float rough, float mu, int n, int mode, int seed);
extern "C" float opbr_test_reciprocity(int preset, float rough, int n, int seed);

int main() {
    const char* names[] = {"white diffuse", "plastic (spec+diffuse)", "white metal", "coat over plastic",
                           "fuzz over diffuse", "glass", "all layers mixed"};
    const float roughs[] = {0.05f, 0.3f, 0.6f, 1.0f};
    const float mus[] = {1.0f, 0.5f, 0.15f};
    int failures = 0;
    std::printf("WHITE FURNACE (expected 1.000)  importance-sampled | uniform-sphere\n");
    for (int preset = 0; preset < 7; ++preset) {
        for (float r : roughs) {
            std::printf("  %-24s rough %.2f:", names[preset], r);
            for (float mu : mus) {
                const float is = opbr_test_furnace(preset, r, mu, 120000, 0, 1);
                const float us = opbr_test_furnace(preset, r, mu, 120000, 1, 2);
                // Rough glass is single-scattering only: allow more loss at high roughness.
                const float tol = (preset == 5 || preset == 6) ? (r > 0.5f ? 0.12f : 0.04f) : 0.025f;
                // Uniform-sphere sampling converges slowly on sharp lobes: use it as the pdf cross-check
                // only where it converges at this sample count (roughness >= 0.5).
                const bool us_ok = r < 0.5f || std::fabs(is - us) < 0.03f + 0.02f * is;
                const bool ok = std::fabs(is - 1.0f) <= tol && us_ok;
                failures += ok ? 0 : 1;
                std::printf("  mu %.2f: %.3f | %.3f%s", mu, is, us, ok ? "" : " <FAIL");
            }
            std::printf("\n");
        }
    }
    std::printf("RECIPROCITY f(o,i) == f(i,o) (reciprocal lobes; max relative error)\n");
    for (int preset : {0, 1, 2}) {
        for (float r : {0.1f, 0.5f, 1.0f}) {
            const float e = opbr_test_reciprocity(preset, r, 100000, 3);
            const bool ok = e < 1e-3f;
            failures += ok ? 0 : 1;
            std::printf("  %-24s rough %.2f: %.2e%s\n", names[preset], r, e, ok ? "" : " <FAIL");
        }
    }
    std::printf(failures ? "\n%d FAILURES\n" : "\nALL PASSED\n", failures);
    return failures ? 1 : 0;
}
