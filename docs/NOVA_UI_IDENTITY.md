# NOVA Studio UI identity: foundation

NOVA's interface should keep the work visible: neutral, layered charcoal surfaces,
one restrained blue for selection and focus, and semantic status colours. Panels
should follow the task rather than compete with the viewport.

The shared Studio palette is `kNovaStudioTheme` in `ui_overlay.hpp`. The previous
palette is retained as `kNovaClassicStudioTheme`; there is not yet a theme selector.
The existing spacing, type scale and control dimensions are unchanged in this first
step to avoid disrupting saved layouts.

## Craft rules

- Use theme tokens for shared surfaces, text and control states. Reserve green,
  amber and red for status and actions, not decoration; do not rely on colour alone.
- Use `accent` for solid controls and focus outlines, and `accent_text` for text
  and small marks on dark surfaces. They have different contrast requirements.
- Use the shared button and icon controls where possible. They centre text using
  measured width and draw icons around the control centre. Check optical alignment
  for each icon, font, scale and state in the running application.
- Prefer readable, untruncated labels; provide a tooltip where space is limited.
  Do not silently shrink text to fit.
- Group related controls, keep a predictable alignment and preserve space for the
  viewport. Do not change interaction behaviour solely for the new look.
- Size buttons from their measured label (padding + `measure_text`), never a fixed
  width: fixed widths clip or crowd labels as soon as the font or wording changes.
- Idle list rows have no fill; only hover and selection draw a background. Low-alpha
  white fills look much brighter on screen than their alpha suggests.
- The status bar is information, not decoration: muted text by default, plain text
  for active toggles, colour only for errors and warnings.

## Icons

All icons are outline icons from `ui_sdf_icons.cpp`: one stroke weight (`t`),
round ends, drawn in a [-1, +1] box with about 0.2 margin. Each icon must have one
unambiguous meaning: Render is an aperture, Scene a landscape frame, Material a
shader ball, Snap a magnet, Rename a pencil, Build a hammer, Rotate/Reset circular
arrows. Do not use solid fills except for the Play triangle and small dots.

Centring is automatic: the atlas baker measures each icon's ink and centres it in
its cell (Play gets a small optical shift right). Do not add per-icon offsets; the
`NOVA icons` test fails if an icon is off-centre or touches its cell edge.

## Scope and verification

Contrast tests cover primary, secondary and accent text on the shared opaque
surfaces, common solid-button ink, and semantic indicators on the panel. All Studio
panels use the shared palette; the remaining fixed colours are content or meaning
(gizmo axes, material previews, the material/status/smart-actor tints, debug
overlays). The classic palette and existing layout persistence remain intact.

To see the UI without a GPU (Linux, Mesa lavapipe), disable the GPU-heavy paths:
`NOVA_NO_RT=1 NOVA_NO_MESH_SHADERS=1 NOVA_NO_HZB=1 NOVA_NO_SW_RASTER=1 nova_guerrilla
--headless --editor --new-scene --frames 3 --screenshot studio.ppm`. With ray tracing
on, lavapipe crashes inside its own shader code before a frame is written.

Before applying further visual changes, inspect the running application at multiple
UI scales, including hover, pressed, disabled and selected states. Check centred
text and icons, clipping, contrast, keyboard focus and layout persistence in the
toolbar, viewport, inspector and the major Studio tools.
