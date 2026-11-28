# Drawing depth masks

Author: Damon V. Caskey

Date: 2026-11-28

## Per-pixel drawing depth

Depth masks assign a drawing-Z adjustment to each source pixel. The GPU adds
that adjustment to the draw's existing Z and compares the result with other
pixels in the same depth pass. For example, a single wall sprite can have a
far section that actors draw over and a near section that draws over actors.

The same companion format works with model frames, script-loaded sprites,
source screens and mesh-map artwork. The color image and optional alpha mask
continue to supply appearance and coverage. Mesh geometry continues to
supply collision.

## Image format and default values

Use a **single-channel, 16-bit grayscale PNG** with the same dimensions as
the original artwork canvas. For a screen, match its exact allocated width
and height. For a mesh, match its visual texture dimensions; the collision
grid can have different dimensions.

When an alpha mask is supplied, it also matches the original artwork canvas
and follows the artwork's crop. The depth image retains the complete canvas;
the renderer accounts for the cropped artwork's original position.

The default mapping is one drawing-Z unit per sample step:

```text
adjustment = sample - 32768
final_pixel_z = existing_drawing_z + adjustment
```

| Stored sample | Default adjustment |
| ---: | ---: |
| 0 | -32768 |
| 32736 | -32 |
| 32767 | -1 |
| 32768 | 0 |
| 32769 | +1 |
| 32800 | +32 |
| 65535 | +32767 |

Fill unchanged regions with the exact stored value **32768**. The decoder
preserves numerical samples without gamma conversion or palette processing.
Every depth sample is valid, including zero. Transparency comes from the
artwork and alpha mask; the geometry-map convention that zero opens a hole
does not apply to depth companions.

Depth sampling follows the final source coordinates after the selected
transform, including flips, cropping, affine mapping and perspective UVs.
It uses nearest numeric sampling independently of the artwork's color
reconstruction filter. Palette swaps, tint and color substitutions preserve
the depth data.

## Attach a mask

### Model frames

```text
frame sprite_png [alpha_png_or_none] [depth_png_or_none]
```

```text
# Ordinary artwork.
frame data/chars/prop/frame.png

# Depth without a separate alpha mask.
frame data/chars/prop/frame.png none data/chars/prop/depth16.png

# Both companions.
frame data/chars/prop/frame.png data/chars/prop/alpha.png data/chars/prop/depth16.png
```

Optional arguments can be omitted from the end. Use `none` in the alpha
position when supplying only depth. An explicit alpha argument, including
`none`, takes precedence over a pending legacy `alphamask` declaration.
Omitting the alpha argument retains that existing declaration's behavior.

Artwork cropping preserves the full-canvas depth alignment. Frames using
the same color image with different companions have distinct cache entries.
Unloading and reloading a cached frame restores its complete image set.

### Script-loaded sprites

```c
void sprite = loadsprite("data/props/wall.png", NULL(),
                         "data/props/wall_depth16.png");

// Existing drawing Z remains the baseline.
drawsprite(sprite, 160, 80, 200);
```

The signature is:

```text
loadsprite(sprite_path [, alpha_path_or_NULL [, depth_path_or_NULL]])
```

Omission and `NULL()` both mean no companion. Supplied images must pass loading
and validation before the sprite is published to the script heap. Failed
companion loads report an error without leaving a partially loaded sprite.

### Screens

```c
void surface = allocscreen(320, 180, "data/props/panel_depth16.png");

// Draw the screen's color content through the existing screen APIs.
// The attached source mask is applied when the screen is composed.
drawscreen(surface, 40, 20, 300);
```

```text
allocscreen(width, height [, depth_path_or_NULL])
```

Width and height remain exact, including widths that are not multiples of
four. The companion belongs to the screen and is released with it. Clearing
or redrawing the screen's color content retains its authored mask.

The authored source mask and the destination's transient depth buffer serve
different purposes. Rendering several objects into a screen does not
implicitly turn its accumulated destination depth into a new source mask.
Supply the intended mask when that screen needs depth variation during a
later composition.

### Mesh maps

```text
meshmap_index 0 0 0 2
meshmap_texture data/terrain/wall.png
meshmap_depth -24 24 data/terrain/wall_depth16.png
```

```text
meshmap_depth adjust_0 adjust_65535 depth_png
meshmap_depth none
```

The command operates on the current `meshmap_index`. The endpoints are
signed drawing-Z adjustments for samples 0 and 65535. They can be fractional,
equal or reversed. The existing `meshmap_layer` supplies the baseline.

Texture and depth can be declared in either order. When both exist their
canvas dimensions must match. Replacements are transactional: a failed load
or mismatched replacement retains the previous resources and settings.
Removing the visual texture retains the independently authored companion;
`meshmap_depth none` removes the companion explicitly.

Scripts can replace or clear a mesh companion through its path property:

```c
set_meshmap_property(maps, id, openborconstant("MESHMAP_PROPERTY_DEPTH"),
                     "data/terrain/wall_depth16.png", -24.0, 24.0);

// Omitting endpoints selects the signed one-to-one default.
set_meshmap_property(maps, id, openborconstant("MESHMAP_PROPERTY_DEPTH"),
                     "data/terrain/other_depth16.png");

// Empty path removes the companion.
set_meshmap_property(maps, id, openborconstant("MESHMAP_PROPERTY_DEPTH"), "");
```

`MESHMAP_PROPERTY_DEPTH` reads the path. The read-only properties
`MESHMAP_PROPERTY_DEPTH_ADJUST0` and `MESHMAP_PROPERTY_DEPTH_ADJUST65535`
read its authored endpoints. Without a companion, the path is empty and the
endpoint getters return the default pair.

## Override the range with drawmethod

`depthrange` replaces the complete endpoint pair for a particular draw:

```text
drawmethod depthrange -48 48
drawmethod depthrange inherit
```

```c
changedrawmethod(entity, "enabled", 1);
changedrawmethod(entity, "depthrange", -48.0, 48.0);
changedrawmethod(entity, "depthrange", NULL());

// Common script drawing state uses NULL() as the target.
changedrawmethod(NULL(), "enabled", 1);
changedrawmethod(NULL(), "depthrange", -16.0, 16.0);
drawsprite(sprite, 80, 80, 200);

changedrawmethod(NULL(), "depthrange", 16.0, -16.0);
drawsprite(sprite, 240, 80, 200);

changedrawmethod(NULL(), "depthrange", NULL());
```

The constant-based API accepts a drawmethod handle or `NULL()` for common
script state:

```c
set_draw_method(NULL(), openborconstant("DM_DEPTH_RANGE"), -16.0, 16.0);
set_draw_method(NULL(), openborconstant("DM_DEPTH_RANGE"), NULL());
```

The long-form property name is `DRAWMETHOD_PROPERTY_DEPTH_RANGE`, available
through the existing drawmethod property APIs. Both endpoints are validated
before either changes. `NULL()` or `"inherit"` clears the override. Overall
drawmethod enable/disable behavior remains consistent with other properties:
setting the script property does not enable a disabled drawmethod. The model
text command enables the frame drawmethod, as other `drawmethod` commands do.

| Getter component | Result |
| --- | --- |
| `DM_DEPTH_SAMPLE_MIN` | Stored adjustment for grayscale sample 0, or `NULL()` when inheriting |
| `DM_DEPTH_SAMPLE_MAX` | Stored adjustment for grayscale sample 65535, or `NULL()` when inheriting |
| `DM_DEPTH_INHERIT` | 1 when inheriting, 0 when overriding |

```c
int inherited = get_draw_method(NULL(), openborconstant("DM_DEPTH_RANGE"),
                                openborconstant("DM_DEPTH_INHERIT"));
```

The default getter component is `DM_DEPTH_SAMPLE_MIN`.

### Effective adjustment

The selected pair comes from the active drawmethod override, then the
asset's authored endpoints, then the default pair `-32768, 32767`. With a
depth image present, the GPU evaluates:

```text
fraction = sample / 65535.0
adjustment = adjust_0 + fraction * (adjust_65535 - adjust_0)
final_pixel_z = existing_drawing_z + adjustment
```

No depth image means zero adjustment. Explicit `0, 0` flattens the image's
depth contribution; inheriting restores its authored or default range.
Equal nonzero endpoints apply a constant offset. Reversed endpoints reverse
the sample interpretation.

Queue entries copy the drawmethod's override values when submitted. The same
asset can therefore be drawn several times with different ranges in one
frame. Updating a range changes draw parameters while the image stays
resident; the renderer performs the per-pixel calculation on the GPU.

## Queue composition and explicit passes

Normal queued sprites, screens and mesh maps use depth automatically when a
companion is present. Ordinary draws in the overlapping drawing-Z range
participate with zero adjustment. Greater drawing Z wins. At equal final
depth, the later draw wins. Queue order remains submitted base Z, then
`sortid`, then original submission order when both keys are equal.

Outside an explicit pass, each queued group containing a depth companion
starts with fresh destination depth while preserving existing color.
Layer-range filtering uses submitted base Z; per-pixel adjustments do not
move an entry into a different requested layer range. Locked `newonly`
selection also applies to that playback. Disjoint drawing-Z groups use
independent normalization, so unrelated distant drawing layers do not reduce
precision in the group's depth adjustments.

Queued mesh entries retain the layer selected at submission and resolve
their current resources at playback. Changing a map's layer after queueing
affects later submissions; replacing or removing its depth companion affects
the pending draw.

For scripts that compose several immediate custom-view draws into one
screen, begin an explicit pass. The following example assumes the meshes'
configured layers and every companion adjustment keep final depths within
100 through 400:

```text
begin_draw_depth(target_screen, minimum_z, maximum_z)
set_draw_depth(drawing_z)
end_draw_depth(target_screen)
```

```c
if(begin_draw_depth(surface, 100.0, 400.0))
{
    // Each immediate mesh uses its existing meshmap_layer as its baseline.
    draw_meshmap(maps, wall_id, surface, NULL(), 0, 0);
    draw_meshmap(maps, doorway_id, surface, NULL(), 0, 0);

    // Immediate sprite/screen/primitive APIs use the selected drawing Z.
    set_draw_depth(220.0);
    drawspritetoscreen(actor_sprite, surface, actor_x, actor_y);

    end_draw_depth(surface);
}
```

Declare a range containing every final drawing Z in the pass, including
companion adjustments. Both bounds must be finite and `minimum_z` must be
less than `maximum_z`. `begin_draw_depth` clears that target's transient
depth while preserving its color and initially selects drawing Z zero.
`set_draw_depth` sets the baseline for subsequent immediate draws.
`draw_meshmap` and `draw_meshmap_projected` select the mesh's current layer
when drawing into the active pass's target. Their `NULL()` drawmethod argument
selects the plain material, rather than common script drawing state.
Queued playback into the same target can join the explicit pass: it uses
queued Z values and leaves the pass open. End the pass before beginning one
for another target. The script functions return 1 for a successful operation
or 0 for an unavailable or mismatched pass; malformed arguments report an
error without changing valid state.

Opaque and fully covered cutout fragments test and write depth. Zero-coverage
fragments leave color and depth untouched. Partially covered or blended
fragments test depth without writing it and retain the engine's ordered
composition behavior. Color transforms continue to operate through the
existing material path.

Depth masks change occlusion. Their values do not displace texture pixels,
modify collision, or supply unseen artwork when the viewing angle changes.
