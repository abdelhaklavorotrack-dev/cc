#include <doctest/doctest.h>

#include "nova/renderer/lod.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/renderer/mesh_cache.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace nova;
using namespace nova::renderer;

namespace {

bool same_mesh(const MeshData& a, const MeshData& b) {
    if (a.vertices.size() != b.vertices.size() || a.indices.size() != b.indices.size()) return false;
    if (a.indices != b.indices) return false;
    return std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(Vertex)) == 0;
}

} // namespace

TEST_CASE("mesh streaming: .nmesh cache round-trips a mesh and its LOD chain") {
    const MeshData lod0 = make_icosphere(4);
    const std::vector<MeshLod> lods = generate_mesh_lods(lod0, 600);
    REQUIRE(!lods.empty());
    const std::filesystem::path p = std::filesystem::temp_directory_path() / "nova_mesh_cache_test.nmesh";
    std::error_code ec;
    std::filesystem::remove(p, ec);
    REQUIRE(meshcache::write(p, lod0, lods));

    MeshData back0;
    std::vector<MeshLod> back_lods;
    REQUIRE(meshcache::read(p, back0, back_lods));
    CHECK(same_mesh(lod0, back0));
    REQUIRE(back_lods.size() == lods.size());
    for (usize i = 0; i < lods.size(); ++i) {
        CHECK(same_mesh(lods[i].mesh, back_lods[i].mesh));
        CHECK(back_lods[i].geometric_error == lods[i].geometric_error);
    }

    // A flipped byte in the payload is caught by the checksum.
    {
        std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(-5, std::ios::end);
        char c = 0;
        f.read(&c, 1);
        f.seekp(-5, std::ios::end);
        c = static_cast<char>(c ^ 0x5A);
        f.write(&c, 1);
    }
    CHECK_FALSE(meshcache::read(p, back0, back_lods));
    // A truncated file too.
    std::filesystem::resize_file(p, std::filesystem::file_size(p) - 7u, ec);
    CHECK_FALSE(meshcache::read(p, back0, back_lods));
    std::filesystem::remove(p, ec);
}

TEST_CASE("mesh streaming: cache key changes with the geometry") {
    MeshData a = make_icosphere(2);
    const std::vector<MeshLod> none;
    const u64 h1 = meshcache::content_hash(a, none);
    CHECK(h1 == meshcache::content_hash(a, none));
    a.vertices[3].position.x += 0.001f;
    CHECK(h1 != meshcache::content_hash(a, none));
    CHECK(meshcache::path_for(h1).extension() == ".nmesh");
}
