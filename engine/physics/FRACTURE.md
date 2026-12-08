# NOVA Fracture

One pipeline that replaces the box-only shatterers (`voronoi_destruction.hpp`,
`DestructionWorld::fracture`, `DestructibleWall`, `LayeredDestructibleWall`).

```
bake (editor)   fracture(parts, params, material) -> FractureAsset -> save_fracture_asset(".nfrac")
runtime         FractureSystem (bonds, damage, support)  <->  FractureBridge  <->  Jolt (JoltFractureBackend)
```

## Bake
```cpp
ConvexMesh wall = make_box_mesh({2.0f, 1.5f, 0.15f}, {0.0f, 1.5f, 0.0f});
FractureParams p;
p.pattern = FracturePattern::Clustered;   // Uniform, Clustered, Radial (glass), Brick, Splinter (wood)
p.cell_count = 160;
p.impact_point = {0.0f, 1.2f, 0.15f};
FractureAsset asset;
std::string err;
if (!fracture({&wall, 1}, p, fracture_material(FractureMaterialPreset::Concrete), asset, &err)) { /* err */ }
save_fracture_asset(asset, "Wall.nfrac");
```
Non-convex art: pass its convex decomposition (CoACD / V-HACD) as several `ConvexMesh` parts.
Bonds are found across part boundaries automatically.

## Runtime
```cpp
FractureSystem fractures;
JoltFractureBackend backend(physics.GetBodyInterface(), Layers::MOVING, Layers::NON_MOVING);
FractureBridge bridge(fractures, backend);
fractures.add_instance({asset_ptr, position, rotation});

// gameplay
fractures.apply_blast(center, 1.5f, 4.0e7f);                // Pa (contact charge ~ tens of MPa)
fractures.apply_projectile(cluster, hit_point, 3500.0f, 0.15f); // J (7.62 mm round ~ 3.5 kJ)
fractures.apply_contact_impulse(cluster, point, impulse, 1.0f / 60.0f); // from Jolt ContactListener

// every frame, after PhysicsSystem::Update
bridge.update();
for (const auto& b : fractures.bond_breaks()) spawn_dust(b.position, b.area); // VFX / audio
```

## What breaks a bond (engineering units)
| Load | Rule |
|---|---|
| Force (contact, blast) | `F / (tensile_strength * area) >= 1` |
| Energy (projectile) | cumulative `E >= fracture_energy * area` |
| Fatigue | repeated loads above `fatigue_threshold` accumulate damage to 1 |
| Gravity (support) | weight of everything a bond holds up `> tensile_strength * area` -> progressive collapse |

Material presets use typical engineering values (concrete 3 MPa / 120 J/m^2, glass 40 MPa / 8 J/m^2, ...).
Tune gameplay by scaling loads, not by editing the physics.

## Verified
| Check | Result |
|---|---|
| Volume conservation (all patterns) | error <= 4e-8 relative |
| Pieces closed & convex, bonds = every internal face | exact surface-area identity holds |
| Mass properties | exact box inertia, rotation invariant, combine == whole |
| Bake 1000 / 2000 cells | 0.09 s / 0.36 s (-O2) |
| Runtime, 4000 pieces + blast | 0.6 ms |
| Jolt 5.2 end-to-end (160-piece wall, 40 MPa charge, 3 s) | 77 bodies, mass conserved, no tunnelling, 0.34 ms/frame |

Run: `ctest -R nova_` (the Jolt test is built when the `Jolt` target exists).

## Merge notes
- `physics/CMakeLists.txt` here lists the sources from the engine snapshot; keep your
  `rigid_body_world.cpp` (and any other sources you added since) in the list.
- `collision_shapes.hpp`: `make_convex_hull(points, indices)` gives exact hull volume/inertia
  (the points-only path still uses the old ~65%-of-box estimate).
- Old destruction headers are untouched so existing apps keep compiling; migrate call sites
  to `FractureSystem`, then delete them.

## Known limits
- Parts must already be convex (decompose first); overlapping parts are not detected.
- Support uses a BFS spanning tree, so load sharing across cycles in grid-like structures is
  approximated (conservative for chains, optimistic for heavily redundant frames).
