#include <doctest/doctest.h>

#include "nova/renderer/texture_streaming.hpp"

#include <cmath>

using namespace nova;
using namespace nova::renderer;

TEST_CASE("texture streaming: UV density of a quad") {
    // 2 m x 2 m quad mapped to UV [0,1]^2 -> 0.5 UV per metre.
    MeshData q;
    q.vertices = {
        {{-1, 0, -1}, {0, 1, 0}, {1, 1, 1, 0}, {0, 0}, {}},
        {{1, 0, -1}, {0, 1, 0}, {1, 1, 1, 0}, {1, 0}, {}},
        {{1, 0, 1}, {0, 1, 0}, {1, 1, 1, 0}, {1, 1}, {}},
        {{-1, 0, 1}, {0, 1, 0}, {1, 1, 1, 0}, {0, 1}, {}},
    };
    q.indices = {0, 1, 2, 0, 2, 3};
    CHECK(texstream::mesh_uv_density(q.vertices, q.indices) == doctest::Approx(0.5f));
    // Tiled 4x: 2 UV per metre.
    for (Vertex& v : q.vertices) v.uv = {v.uv.x * 4.0f, v.uv.y * 4.0f};
    CHECK(texstream::mesh_uv_density(q.vertices, q.indices) == doctest::Approx(2.0f));
    // No UVs at all -> unknown.
    for (Vertex& v : q.vertices) v.uv = {0, 0};
    CHECK(texstream::mesh_uv_density(q.vertices, q.indices) == 0.0f);
}

TEST_CASE("texture streaming: needed mip follows distance") {
    const f32 fov = 2.0f * std::atan(0.5f); // tan(fov/2) = 0.5 -> one pixel = d / screen_h metres
    const f32 h = 1000.0f;
    // 1024 texels over 1 m (1 UV per metre). At 1 m a pixel is 1 mm = 1.024 texels -> mip 0.
    CHECK(texstream::needed_mip(1024.0f, 1.0f, 1.0f, fov, h) == 0u);
    // Each doubling of distance halves the texels needed.
    CHECK(texstream::needed_mip(1024.0f, 1.0f, 2.0f, fov, h) == 1u);
    CHECK(texstream::needed_mip(1024.0f, 1.0f, 8.0f, fov, h) == 3u);
    CHECK(texstream::needed_mip(1024.0f, 1.0f, 64.0f, fov, h) == 6u);
    // Closer than mip 0 needs is still mip 0; bias moves it.
    CHECK(texstream::needed_mip(1024.0f, 1.0f, 0.1f, fov, h) == 0u);
    CHECK(texstream::needed_mip(1024.0f, 1.0f, 8.0f, fov, h, 1.0f) == 4u);
    // Doubling the screen height asks for one mip sharper.
    CHECK(texstream::needed_mip(1024.0f, 1.0f, 8.0f, fov, 2.0f * h) == 2u);
    // Bad inputs are harmless.
    CHECK(texstream::needed_mip(0.0f, 1.0f, 8.0f, fov, h) == 0u);
    CHECK(texstream::needed_mip(1024.0f, 0.0f, 8.0f, fov, h) == 0u);
}

TEST_CASE("texture streaming: BC chain sizes") {
    // 256x256 BC7 (16 B / block): mip 0 = 64*64 blocks.
    CHECK(texstream::bc_chain_bytes(256, 256, 0, 1, 16) == 64u * 64u * 16u);
    const u64 full = texstream::bc_chain_bytes(256, 256, 0, 9, 16);
    const u64 tail = texstream::bc_chain_bytes(256, 256, 2, 9, 16);
    CHECK(tail < full / 15u); // dropping the top two mips frees ~94%
    // Mips smaller than a block still take one block.
    CHECK(texstream::bc_chain_bytes(4, 4, 2, 3, 8) == 8u);
    CHECK(texstream::bc_chain_bytes(4096, 1024, 0, 13, 16) > texstream::bc_chain_bytes(4096, 1024, 1, 13, 16));
}
