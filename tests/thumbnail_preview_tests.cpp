// Thumbnail / preview rendering tests. Needs the renderer, so this file is only built with NOVA_WITH_VULKAN
// (moved out of asset_vfs_tests.cpp so the editor tests also build without Vulkan).
#include "nova/editor/thumbnail_cache.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <system_error>

TEST_CASE("editor.preview: decimated GLB preview is watertight-ish and renders") {
#ifdef NOVA_TEST_ASSET_DIR
    const std::filesystem::path bottle = std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Models" / "Crystal_Bottle.glb";
#else
    const std::filesystem::path bottle = std::filesystem::path("assets/Models/Crystal_Bottle.glb");
#endif
    std::error_code ec;
    if (!std::filesystem::exists(bottle, ec)) return;

    auto pm = nova::renderer::load_preview_mesh_fast(bottle, 3600u);
    REQUIRE(pm.valid());
    CHECK(pm.tris.size() <= 3600u * 3u);
    CHECK(pm.tris.size() >= 400u);
    CHECK(pm.orig_tris > 3600u);

    auto px = nova::editor::render_preview_mesh_rgba(pm, 256u, 0.62f, 0.30f, false, 2u);
    CHECK(px.size() == 256u * 256u * 4u);
    CHECK(nova::renderer::save_image_png(
        std::filesystem::temp_directory_path() / "nova_bottle_preview.png",
        nova::renderer::ImageData{256u, 256u, std::move(px)}));

    auto pm_full = nova::renderer::load_preview_mesh_fast(bottle, 60000u);
    REQUIRE(pm_full.valid());
    CHECK(pm_full.tris.size() == pm_full.orig_tris);
    auto px_full = nova::editor::render_preview_mesh_rgba(pm_full, 256u, 0.62f, 0.30f, false, 2u);
    CHECK(px_full.size() == 256u * 256u * 4u);
    CHECK(nova::renderer::save_image_png(
        std::filesystem::temp_directory_path() / "nova_bottle_preview_full.png",
        nova::renderer::ImageData{256u, 256u, std::move(px_full)}));
}
