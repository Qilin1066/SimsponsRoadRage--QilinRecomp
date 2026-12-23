# Graphics: Direct3D over the Vulkan renderer

`recomp/runtime/host/d3d.cpp` is the Direct3D 8 layer, seeded from the Barbie recomp's (XDK 5558), which was itself taken from Ghoulies' (5659). It has been ported to this game's D3D8, XDK **4034**. That library is much older: its device object, render-state numbering, push-buffer code and frame-buffer set-up all differ. Every address and offset in `d3d.cpp`, `aspect.cpp` and the `d3d:` blocks of `game.hpp` was read from this executable, not carried over. This file records those findings.

**Where it stands:**
- **Working:** the game creates its device (640×480, A8R8G8B8, two back buffers, D24S8, presentation interval 1, multisample type `0x1121`, swap effect DISCARD), plays its Bink movies (the Radical logo, the intro, the front end's opening) and draws its title screen ("Press Start").
- **Unregistered:** a Direct3D function that is neither lifted nor replaced stops the runtime with its name (`host.cpp`'s `call_unlifted`).
- **Argument checks:** each replacement is registered by name, and its argument bytes are checked against `xdk_ret_bytes.inc`. A replacement whose function this build lacks also stops the runtime at registration.

## The design: lifted setters, native device
Unlike the sisters, which replaced many state setters natively, this port lifts every function whose only work is memory. What touches the GPU or the display is native.

**Lifted** (`game.hpp`, the `d3d:` blocks):
- **The state setters:** render and texture-stage states, transforms, the viewport and scissors, the material and lights, textures, palettes, streams and indices, vertex shaders (create, load, select, constants), pixel shaders, the render target and the screen-space offset.
- **Resources:** creation, description, references, destruction, and surface and texture locks.
- **The device's start-up state:**
  - `0x159110`: the GPU's initial methods and `SetShaderConstantMode(0)`.
  - `CDevice_InitializeFrameBuffers` `0x1593D0`: it allocates the frame buffers and the depth buffer as the original does.
  - `0x1591F0`: the default state.
- **The complex render-state setters:** `SetRenderStateNotInline` calls them through the table at `0x17459C`, for states 117–145.
  - They are start-up roots, because the closure doesn't scan D3D's code section for that table (`SetRenderState_EdgeAntiAlias`, `0x15A210`, among them).
- They keep D3D's state where D3D keeps it, and they write GPU methods through the device's push pointer into a 1 MB **sink** that nothing reads.

**Native** (`d3d.cpp`):

| Function | What it does here |
|---|---|
| `Direct3D_CreateDevice` `0x158F20` | the renderer and window; then D3D's own set-up, lifted (above); `SetVertexShader(D3DFVF_XYZ)`, `SetRenderTarget`, identity gamma ramps, the first clear |
| `D3DDevice_Reset` `0x15B700` | validates the requested color, depth, sample mode, and buffer layout, then rebuilds the implicit surfaces while retaining offscreen resources |
| `D3DDevice_Release` `0x15B4F0` | runs the guest resource cleanup on the last reference, then releases the host device and push-buffer storage |
| `D3DDevice_SetGammaRamp` `0x15B200` | into the device's ramp for the frame (the swap count's parity) and to the renderer; `GetGammaRamp` is lifted and reads it back |
| `D3DDevice_Clear` `0x15C9B0` | clipped to the viewport, as the original |
| `D3DDevice_DrawVertices` `0x165550`, `DrawIndexedVertices` `0x1655F0` | the draw, from D3D's state |
| `D3DDevice_CopyRects` `0x15BC80` | between compatible 32-bit or RGB565 surfaces; frame to texture on the GPU; a surface into a frame buffer (the movies, below) |
| `D3DDevice_Swap` `0x1652F0` | flip, pacing, the menu; keeps the swap count at `+0x2C38` |
| `D3DDevice_MakeSpace` `0x15E2C0`, `0x15E2D0` (room for n dwords) | rewind the push-buffer sink |
| `CDevice_KickOff` `0x15DE70`, `D3D_KickOffAndWaitForIdle` `0x15E310`, `D3DDevice_BlockUntilIdle` `0x15B530`, `D3D_BlockOnTime` `0x15E010` | return: the renderer's work is done by the time Swap returns, and every draw copies what it reads |
| `D3D_BlockOnResource` `0x15E330`, the lock's wait `0x15E3B0` | the CPU may write the resource: render-target textures come back to guest memory, and frame buffers are copied out |
| `D3DVertexBuffer_Lock` `0x165480`, `D3DPalette_Lock` `0x1653F0` | the data's cached-window address (plus the offset) |
| `D3DDevice_SetTile` `0x15C6D0` | the memory controller's tiling: nothing here |

**Visibility tests.** `BeginVisibilityTest` (`0x15C640`), `EndVisibilityTest` (`0x15C670`) and `GetVisibilityTestResult` (`0x15B5B0`) use Vulkan occlusion queries. Road Rage submits the indexed report at End. The engine's thunks at `0x13A870`, `0x13A880` and `0x13A890` occupy slots 5–7 of Pure3D's extension vtable at `0x1D48AC`. The original audit found extension `0x500002` only in the display context's lookup (`0x13A920`), and found a request for extension `0x500003` at `0xAFFFE`.

**Guest surface memory.** Offscreen 32-bit color and depth surfaces use the declared row pitch for memory bounds and CPU-write tracking. Only pixel bytes are hashed; row padding is excluded. The last row is included even when it lies beyond the tightly packed image size. Changing a linear color view's pitch invalidates its cached GPU image. Upload and readback validate the complete addressed span before touching guest memory.

**Caller-owned vertices.** `DrawVerticesUP` reads each enabled attribute at its declared byte offset from the caller's pointer and stride. Ordinary vertex-buffer stream indices and buffered override state do not redirect that input. Buffered `SetVertexShaderInput` overrides still require verified explicit array state. Resource destroy and lock return addresses are selected from each title's SDK descriptor; Crash and Scarface no longer inherit Road Rage's destroy classifier.

**Fixed-function texture inputs.** Plain `TEXCOORDINDEX` values select an available UV set independently for each destination texture stage, including reuse of set zero by stage one when only one set is supplied. Matrix validation and constant packing use the selected set's component count. Identity routing preserves its shader cache key, while remapped routes get distinct keys. Untransformed one-component inputs use the fetch defaults `(s, 0, 0, 1)`. `COUNT4` with three- or four-component input preserves the full matrix and transformed fourth component. The invalid two-component nonprojected `COUNT4` and projected `COUNT2` combinations remain rejected, matching the retail dispatch table. Camera-space coordinate generation remains outside these additions.

**Unwritten back-face colors.** A programmable shader can enable two-sided color selection without writing `oB0` or `oB1`. The translator initializes those results to `(0,0,0,1)` and preserves untouched components of masked writes, consistent with [NVIDIA's vertex-result register specification](https://registry.khronos.org/OpenGL/extensions/NV/NV_vertex_program.txt). The pixel shader selects those values on the appropriate face. Removing the older rejection lets Dark Summit continue beyond the later First Cut draw that previously stopped. Focused GPU checks cover unwritten and partially written back-face colors.

**Rectangular patches.** `DrawRectPatch` (`0x166C30`) tessellates the control grid on the CPU and submits the mesh through the existing Vulkan draw path. `DeletePatch` (`0x1673E0`) removes the cached mesh. Pure3D's prim buffer (vtable `0x1D49E0`) draws (`0x13BD90`, call at `0x13BDE2`) and frees (`0x13B9F4`) rectangular patches for primitive type 5, with 16 control points per patch. The original disc scan found 1,381 Pure3D prim groups (chunk `0x00010002`), all type 0 (694 triangle groups) or type 1 (687 strip groups).

**Multisampling:** the game asks for `D3DMULTISAMPLE_2_SAMPLES_MULTISAMPLE_QUINCUNX` (`0x1121`).
- On the console that frame is drawn twice as wide and filtered into a separate front buffer at Swap.
- Here the two-sample multisample types (`0x1021`, `0x1121`) are drawn at the frame's size, and anti-aliasing is the renderer's (the settings).
- During `InitializeFrameBuffers` (and in `Reset`), D3D is shown `D3DMULTISAMPLE_NONE`, so its frame buffers, sample scale and swaps are the plain ones.
- The game's own parameters are put back afterwards.

## This build's layout
**Globals:**

| What | Where |
|---|---|
| `D3D_g_pDevice` (and a copy) | `0x1786B0` (`0x1786B4`) |
| the device object | static, `0x175A50` (0xB18 dwords) |
| push-buffer and kick-off sizes | `0x1786BC`, `0x1786B8` (defaults `0x80000`, `0x8000`) |
| "device made" | `0x176004` |
| dirty flags | `0x1788B8` |
| index data | `0x1788B4` |
| `D3D_g_Stream` (16 × {stride, offset, vertex buffer}) | `0x1786C0` |
| texture-stage states (32 dwords a stage) | `0x1788C0` |
| `D3D_g_RenderState` | `0x178AC0` |
| the FVF shader object | `0x178780` |
| the attribute remap table (the identity) | `0x1F5F00` |
| the passthrough (XYZRHW) programs | `0x1749D8` (no fog table, `0x30` dwords), `0x174928` (no perspective, `0x2C`), `0x174868` (`0x30`) |
| fog constants | `0x17557C` (8192, for start = end), `0x1C1998` (exp), `0x1C1994` (exp2) |

**The device object:**

| Offset | Field |
|---|---|
| `+0`, `+4` | push pointer and limit |
| `+8` | flags: `0x2` no perspective, `0x10` recording, `0x800` drawn, `0x4000` copy swap, `0x8000` half-pixel offset |
| `+0x1C`, `+0x20` | the indices' base vertex; the last draw's |
| `+0x4E8`, `+0x4EC` | the pixel shader's handle; it has its own final combiner |
| `+0x4F8`, `+0x4FC`, `+0x500` | the vertex shader object, its handle or FVF, the program's first slot |
| `+0x508`, `+0x50C`, `+0x510` | light records, which follow the table below |
| `+0x5B4` | references |
| `+0x5B8`, `+0x5C0`, `+0x5C4` | w-buffer terms, w scale, z scale |
| `+0x5CC`, `+0x5D0` | multisample scale |
| `+0x8D0` | transforms (64 bytes each) |
| `+0xB50` | viewport |
| `+0xB68` | screen-space offset |
| `+0xB70`, `+0xBB4` | material, back material |
| `+0xBF8`, `+0xC08` | textures, palettes (four each) |
| `+0xD18` | vertex constants' shadow (192 × 16 bytes) |
| `+0x1918` | program memory's shadow (136 × 16 bytes) |
| `+0x21DC`–`+0x21E4` | multisample type, swap effect, interval |
| `+0x21F0`, `+0x21F4` | render target, depth |
| `+0x21F8` | frame-buffer count |
| `+0x21FC`… | the frame buffers by role: back, front, next; their objects are embedded at `+0x220C`, 0x18 each |
| `+0x2208` | the automatic depth buffer |
| `+0x25F8` | two gamma ramps of `0x300` bytes, with pending flags at `+0x2BF8` and the current slot at `+0x2C00` |
| `+0x2C38` | the swap count |

The light records at `+0x508`:
- they are `0x90` bytes each, with a `D3DLIGHT8` first;
- the flags are at `+0x68`: 1 set, 4 enabled;
- the enabled lights form a list from `+0x510`, linked through `+0x8C`, the most recently enabled first;
- the lighting set-up (`0x1622B0`) gives the GPU the first eight.

The vertex shader object:
- flags at `+4`: `0x2` pre-transformed, `0x10` program, `0x400`/`0x800`/`0x1000`/`0x2000` diffuse/specular/back diffuse/back specular present;
- attribute slots {stream, offset, format} at `+0x14 + 16·n`.

**Render states:** XDK 4034 numbers them its own way.
- 0–56: the pixel shader's registers.
- 57–81: the simple states, which keep the sisters' numbers.
- 82–116: the deferred states, ten fewer than XDK 5659 (`FOGENABLE` 82, `LIGHTING` 92, `AMBIENT` 105, the point states 106–113).
- 117–145: the complex states, each kept by its setter (`PSTEXTUREMODES` 117, `VERTEXBLEND` 118, `FOGCOLOR` 119, `TWOSIDEDLIGHTING` 122, `NORMALIZENORMALS` 123, `ZENABLE` 124, `STENCILENABLE` 125, `STENCILFAIL` 126, `FRONTFACE` 127, `CULLMODE` 128, `TEXTUREFACTOR` 129, `ZBIAS` 130, `EDGEANTIALIAS` 132, `LINEWIDTH` 138).
- `d3d.cpp`'s `Rs` enum has them, checked against these tables:
  - the defaults (`0x174608`);
  - the deferred states' dirty bits (`0x1B7798`);
  - the simple states' methods (`0x1B7970`);
  - the setters' table (`0x17459C`).

## Drawing
A draw reads D3D's state where the lifted setters left it:
- **Programs:** a program comes from the program-memory shadow at the object's slot (`+0x500`), and its constants from the constant shadow.
- **Pre-transformed vertices** take the original's own passthrough program (chosen as `0x15D690` chooses it), with c-96 and c-95 computed as it loads them.
- **The fixed-function pipeline** is generated as an NV2A program (transform, lighting, texture transforms, fog, points), with D3D's texture-stage operations as register combiners.
  - Its vertex format is the FVF at `+0x4FC`, or, for a shader made from a declaration alone (the engine's, `0x13F310`), the same FVF made from the object's attribute slots. The vertices are read by the slots' own formats, so a declaration's normal may be three floats, packed (`NORMPACKED3`, `0x16`: the front end's models) or three normalised shorts.
- **A stage without its texture:** a texture-stage operation that reads `D3DTA_TEXTURE` on a stage with no texture set passes the current colour (the diffuse at stage 0) through, its output kept, as the original's flush makes it (`0x164220` gives the argument register −1, and `0x16468E`, finding input A's byte `0xFF`, sets the inputs to current × 1). The texture unit itself would read (0, 0, 0, 1): until this was followed, the front end's sky (a blue gradient drawn with no texture) and a character standing by the race's road came out black.
- **Absent colours:** an attribute the vertices lack reads the GPU's register for it. The game never writes those registers itself, so the ones `SetVertexShader` sets for a fixed-function shader are taken from its flags at the draw: diffuse and back diffuse white, specular and back specular black.
- **Lighting:** this build's `0x1622B0` was read for it.
  - A directional light's half vector, without a local viewer, is the direction to the light plus (0, 0, −1) (`0x175580`), normalised.
  - `LOCALVIEWER` counts only with lights enabled.
- **Fog:** the fog unit is set as `0x161980` sets it.
- **The viewport's scale and offset:** set as `0x15AAC0` sets them, with half a pixel off under the device's flag `0x8000`.
- **Bookkeeping:** the draw does what the original's flush does to D3D's own records. The dirty flags keep only `0xC0000020`, the base vertex goes to `+0x20`, and the "drawn" flag is set.
- **The state translated only when it changes** (`translate_state`, `StateInputs`, as GBTGhoulies' cbac697 has it): the vertex program chosen, the fixed-function program, the register combiners and their uniforms, blending, depth, stencil, culling and the scissor are the draw before's when the render-state values the draw reads, the texture-stage table, the device's shader, viewport and flags words, the vertex shader's flags (and a fixed-function declaration's formats), which stages have a texture, the enabled lights and their types, the selected program's hash, the primitive and the vertex inputs are all as they were, and the textures sampled have the same dimensions and (for linear ones) sizes. The textures are still looked up and bound at every draw, and the vertex uniforms made. A texture's format isn't part of the comparison: what the translation takes from it is the dimensions and sizes, compared when the textures are bound, and the race's draws change textures of different formats with everything else the same. On the race script (6,000 frames under `--virtual-time`) 42.7% of draws are translated so (16.8% with the formats compared), and the translation's time a frame falls by about a fifth. `QILIN_CHECK_STATE_CACHE=1` translates every such draw afresh too and reports any difference (none in 1.2 million); `QILIN_DRAW_STATS=1` prints the share kept.

## The game's 3D and 2D
The game's engine is Radical's Pure3D (the XBE has RTTI: `cRenderEngine`, `GameLoopInfo`, `CGameTimer`…).

### The cameras
**SetFOV:** the cameras take a horizontal field of view and an aspect ratio. `0xD39D0` is SetFOV(fov, aspect).
- It is thiscall, with `ret 8`, and is slot 1 of the camera vtables `0x1C456C`, `0x1C2534` and `0x1C51E8`.
- It stores fov at `+0x50` and aspect at `+0x54`.
- It builds the camera's culling planes from half the fov across, with the vertical angle `atan(tan(fov/2)/aspect)`.

**The values the game passes:**
- the game's code: one player 70° and 4/3 (`0x45DE8`); two players one above the other 68° and 8/3 (`0x45DCD`, `0x69C05`), side by side 48° and 0.97 (`0x45DBB`) or 16/15 (`0x69C7E`); the start-up screens' camera 90° and 1.33333 (`0x91B81`); the camera's default (`0xD3E44`) 90° and 4/3, with near 1 and far 1000.
- the art's: Pure3D's camera chunk (read at `0xCEE40` into a `tVectorCamera`) carries its own fov and aspect, which it gives SetFOV from the file. The front end's road, its driver-select car and the loading screen's Bart are drawn through such cameras (the title screen's has aspect 1.49995).
- camera animations (`0xC8B5C`): a new fov each frame, with the aspect read back from the camera.
- The camera classes, each with SetFOV at slot 1: `tCamera` (`0x1C456C`), `tPointCamera` (`0x1C2534`), `tVectorCamera` (`0x1C51E4`).

**From camera to projection:**
1. Each frame the camera hands near, far, fov and aspect to the Pure3D context (`0x13DDC0`).
2. `0x139F50` builds `D3DTS_PROJECTION` from them, on its stack: half-width tan(fov/2)·near, half-height that over the aspect.
3. It sets the viewport and calls `SetTransform`. Vertex-shader paths read the projection back with `GetTransform`.

**Hor+:** `aspect.cpp` widens both values at SetFOV's entry (`projection_built`, a `before_entry` hook at `0xD39D0`).
- The fov becomes 2·atan(tan(fov/2)·k) and the aspect is multiplied by k, with k = A/(4/3).
- The vertical view is kept. The projection, the culling planes and everything that reads them back widen together.
- Every aspect is widened, the code's and the art's alike, except one this hook gave: a camera set again from its own widened values is left as it is, and one given a new fov with its own widened aspect (an animation) has the fov widened against the aspect it was given first. Another camera's widened aspect stops the runtime, named.
- After a change of shape in the settings menu, the cameras it widened are set again from the game's values (`rewiden_cameras`, from Swap). This happens only for cameras that still hold what they were given and still have a camera vtable.
- Until 0.2.0 only the code's three one- and two-player aspects were widened: the art's cameras (the front end's road and car, the loading screen's Bart), the side-by-side 16/15 and the start-up camera stayed 4:3, stretched with the frame. Checked headless on the race script (`docs/runtime.md`): at 4:3 every dumped frame (every 300th to 4200) is byte-identical to before; at 16:9 only the front end's road and car and the loading screen's Bart change (frames 1800–2700), the driver-select car's right edge moving from x 343 to 337 of 640 (320 + 23·¾) with its top kept at y 296. At 32:9 the wider view reaches past the front end's set at the bottom corners (the clear colour shows there), as Hor+ does.

### Draw distance

**F1 → Game → Draw distance** scales Road Rage’s camera far plane from 1× to 16×. The perspective setup and the point and bounds visibility tests use the same distance. The night cheat keeps the game's own distance: it gives the race's camera a far plane of 400 instead of 20,000 (`0x45E02`), past which its fog is black, and further only brought back the clouds, which have no fog, white in a black sky.

### The projections
SetFOV's cameras are the only 3D views. The Pure3D context's projection builder (`0x139F50`) has three kinds (`SetProjectionType`, `0x13DD20`, context vtable `0x1D46A0` slot `0x4C`; near, far, fov and aspect by slot `0x5C`, `0x13DDC0`):
- **type 0**, perspective: the cameras', and a 90° 4:3 perspective (`0x102390`, set on the context directly) through which the GUI's text and signs are drawn (below);
- **type 1** (`0x13A096`), orthographic over the 4:3 screen normalised: `_11` = 2, `_22` = 2·aspect (x across 1, y across 1/aspect, centred), depth from near and far. Its users are the GUI's classes, each with an aspect of its own: `CGuiSprite::Render` (`0x8E0A0`, aspect 4/3 at `0x218CEC`, sprites offset by (−0.5, −0.375) so they are laid out in 0–1 across, 0–0.75 down), `CGuiHudIcon::Render` (`0x84FA0`, 1.333: the race HUD's clock and coin, 3D models drawn flat), `CNavMap::Render` (`0x38D90`, 1 in its square viewport: the race map), and the start-up screens (`0x918A0`, `BootCheck` `0x92FE0`: 1.33). It is 2D laid out for the 4:3 screen, not a view: widening it would move and cut that layout. It is left as the game builds it, and its draws, orthographic, are placed for the wider picture by the HUD setting with the rest of the 2D (below; checked at 16:9: every type 1 draw of the race script is placed so, the EA logo 294 pixels of 640 wide against 392 at 4:3);
- **type 2** (`0x13A024`), 640×480 pixels (below).

### The HUD and menus
**The projection:**
- 2D is drawn through Pure3D's projection type 2: an orthographic matrix over 640×480 pixels, origin top left (`0x13A024`: `_11` = 2/W, `_22` = −2/H, `_41` = −1, `_42` = 1).
- Its viewport is (0, 0, W, H). W and H come from the display object (`0x138100`, `0x1380F0`: 640, 480).
- Callers switch to it with `SetProjectionType(2)` (`0x13DD20`; for example `0x61189` and `0x6A681`).

**The vertices:**
- They are XYZ, not pre-transformed: Pure3D's declarations always put a three-float position at v0 (`0x13F310`).
- They go through the fixed-function pipeline with a flat matrix.
- So the HUD setting places them as the sisters' flat draws are placed (`d3d.cpp`).
- Type 1, the normalised projection (The projections, above), is placed the same way.

**The race's HUD** (the timer, the money and their icons) is not flat: it is 3D, drawn in front of a camera of its own with a 90° view at 4:3 that the game never widens (it isn't a camera `SetFOV` reaches), as the GUI's text and signs are (`0x102390`). It is 2D laid out for the 4:3 screen all the same, and placed as the flat draws (at 32:9 the timer and the money sit at the left edge at their own shape). At 4:3 nothing changes.

**2D or 3D** (`flat_layer`) is told from the transform the draw's vertices are placed by, with no list of cases:
- pre-transformed vertices are screen pixels: 2D;
- an orthographic projection (types 1 and 2) is 2D;
- a perspective is a camera's view if it was built with an aspect a camera was given (`camera_aspect`, `aspect.cpp`: every camera `SetFOV` reaches is widened to the picture), and 2D laid out in 3D if it was built for the game's 4:3 screen (the display's 640/480, as `0x102390` computes it) and no camera has that aspect. One that is both, or neither, stops the runtime, named. At 4:3 the two are one shape and nothing is placed: a perspective counts as a view there, and in a texture.
- The fixed-function pipeline places by D3D's transforms: the aspect is the projection's `_22`/`_11`, as `0x139F50` builds it from the camera's; a projection that is neither orthographic nor a perspective along z stops. A vertex program places by its own constants, which needn't follow D3D's projection (one of the front end's draws is orthographic while D3D's projection is still a perspective), so its position matrix is read: orthographic if its w row is constant, else the aspect is its y row's length over its x row's, each without its part along the w row (an off-centre projection's). A program that doesn't place by one matrix (skinned models) is 3D.
- A 2D draw's extent on screen is its vertices through that matrix (or as given), read from the guest's stream when they are kept in the vertex arena (they weren't placed before: a draw of 16 or more vertices from a vertex buffer). One laid out in 3D that reaches behind the eye (the front end's overhead wire) goes past the screen's edges every way, so it stays across the frame as the fades do.

This replaced a test of the composite's rows being still 4:3 long at a wider picture, which a camera given 1/k of 4:3 would have passed as well. On the race script the dumped frames (every 300th to 4200) are byte-identical to 0.2.0's at 4:3 and at 16:9. The map in the bottom left corner draws, flat and 3D, in a viewport of its own (45, 315, 125×125). A viewport in a frame buffer less than half the frame across and down is taken as such an inset (a split screen's views are a whole side long) and squeezed back to its shape whole, its draws, scissor and clears alike, about the screen's edge it's nearest, as the flat HUD is placed (`inset_squeeze`; about the middle with the HUD setting "middle", not at all with "stretched").

**Custom HUD placement** (the Display page's HUD section, `hud_placement = custom` with `hud_inset_x` and `hud_inset_y`, 0–25%; Hit & Run's design, made to act on this game): in a race, a line of the flat 2D or the 3D HUD whose group lies in a corner (a third of the frame across and down from it) is squeezed about that corner's side rather than the line's own nearest edge, and moved so the group's outer edges sit the insets asked for from the screen's (0: against them; `hud::corner_placement` in `host/hud_placement.hpp`). A line in the left or right third of the frame takes its corner from its side: it is joined by every flat draw of the last frame on the same side (its middle in that third) within 10% of the frame's height of it, until none is (a timer and the score under it, a column of button prompts, but not a bar in the middle beside them), so a corner's pieces move as one and keep their places relative to each other; a group whose middle is in the middle third down stays, but for the map, which always goes to the nearer corner (the second player's, at the first's place in the whole frame, is just above the bottom third of its own view); the destination's picture, told by the four thin strips of its frame, and the caption under it are a group of their own (`hud::split_framed_pictures`), or they took a head-to-head's flag and money out of the top third and down with them; what is drawn wholly off the frame joins nothing (that picture waits off the left side for the whole of a trip, beside the clock); the map's viewport is put in that layout once a frame, so the map, its frame and its icons share an anchor, and the map's own draws, scissors and clears move with it (`inset_squeeze`). The move is a translation of the program's screen offset (c-37, or c-95 for pre-transformed vertices) before the squeeze, so nothing changes size. Groups in the middle third across or down (messages, the countdown) and the front end are left as the HUD setting places them; at 4:3 and with the HUD stretched the corners are moved without a squeeze. "Original" leaves every frame as before.

**Boards** (the pause menu's pages, Mission Over): in a race, a piece drawn after a board and overlapping it is placed with the board (`hud::board_under`), so Sound Settings' arrows and Quit's traffic light stay on it. The race's HUD is drawn before the board and keeps its own place, though the two touch. (Pieces were once joined to the board by touch, in any order: Mission Over's timer jumped to the board and back as its digits moved a pixel, issue 11.) With the custom placement, a corner is held to the outermost edge of its last 128 to 256 vblanks (`hud::SteadyEdges`; counted in sixtieths of a second, so it holds as long at 144 frames a second), so the clock's pulse doesn't move the timer beside it.

**The front end** draws through the same 4:3 camera and flat, but as one composition: signs, portraits and text placed against each other and against widened 3D (the billboard, the cars). Re-anchoring its pieces at the edges took the text off its signs, so a frame with no map (a flat draw in a viewport of its own, this frame or the last) is the front end's, unless the game's main loop says it is in a race (the context word at `0x206944`, `road_rage_front_end`: a cheat hides the map, and the race's HUD went to the middle with it), and there every 2D piece is squeezed about the middle, each alone (a sign lines up with the overhead wire's pieces, which would make a row across the frame), whatever the HUD setting; single draws across the whole frame (the wire, fades) stay across it.

**The rating screen's television** (`0x90050`) is an inset viewport in the front end with a camera of its own in it, Krusty's. The viewport is squeezed about the middle like the sign and the set around it. The camera is a `SetFOV` one and widened already, so its picture is moved with the viewport and not squeezed again (`hud::camera_inset_shift`); squeezed twice and about the screen's edge, Krusty stood beside the set, thin.

**Messages that slide** ("You got the passenger!", "STOP AND PICK SOMEONE UP!") are wider than half their view, so their place is the middle. As one leaves the view its squeeze goes gradually from the middle to the side it leaves by (`hud::squeeze_about`); it jumped when its middle crossed into the outer third. The line's pieces of the last frame are taken where they are now (`hud::slide_of`), or it and its last place together made a line as wide as the frame, which isn't squeezed. With the custom placement a message neither joins a corner nor moves one it passes, and a group that reaches past its view's side, sliding (the destination's picture and its caption), isn't placed until it is in. A small sprite (under a tenth of the picture's height each way) isn't looked for in the last frame: the digits of the clock and the money are laid out again as they change, so a digit's likeness there is its neighbour, not itself.

**From the middle to a corner** (the trip's stopwatch and tip, flying into the money at a drop-off): a piece goes with the side wholly in the outer quarters of its view and not at all in the middle third, evenly in between (`hud::side_share`), in the squeeze and in the custom placement both, or it jumped an eighth of the picture where the third began.

**MISSION COMPLETED!** drops in past the clock. A message on the move doesn't make a line of a digit that stands (`hud::passes`): the clock's digits went to the middle for the frame they were level.

**The starting light** grows past the frame as it goes (`hud::zoomed_past`: taller than 1.25 of it). A bar across most of the frame that far out of it is neither a board the HUD lies on nor a picture across the frame, so the light stays in shape and the clock behind it stays put.

**GAME OVER** and MISSION FAILED!: the game's word says it is loading its way out and the map is gone, as at a loading page, but the clock and the money still stand there. While each frame's are where the last frame's race HUD had them (`hud::stands`), they keep the race's places.

**The front end's edges:** its sky is a gradient quad in the type 1 projection whose corners the game puts at (−0.0023, 0.748) and (0.996, 0.155), a pixel or two short of the frame's top and right edges, so rows 0–1 and columns 638–639 keep the clear colour (`0xFF8FD7DE`, a light cyan) at 4:3. That is the game's own geometry, which the console draws the same (its quincunx frame covers no more), where the television's overscan hides it; it isn't changed.

### The movies
The movie player (around `0x1282A0`) has Bink decode each frame (`BinkCopyToBuffer`, `0x196C70`, flags `0xB0080003`: 32-bit, the whole frame, `BINKCOPY2XW`) into a linear A8R8G8B8 image surface of twice the movie's width (1280×480 for the disc's 640×480 movies), made by the display object's `0x1387A0` and locked for the copy. The display object's blit (`0x138660`, slot 15 of the vtable at `0x1D4628`) then copies it with `CopyRects` from (0, 0) into the back buffer at the rectangle's corner.

The width is the game's multisample type's: with `0x1121` (two samples across) the console's back buffer holds 1280×480 samples, and the game addresses it so. Here the frame buffers are 640×480 (Multisampling, above), so a copy into one takes the mean of each pixel's samples, as the console's filter does at Swap; the movies' doubled pixels come out exact. A rectangle that splits a pixel's samples, or a copy out of a multisampled frame buffer, stops the runtime.

A movie keeps its 4:3 shape on a wider picture (`show_movie_shape`): a frame whose back buffer got a whole picture from the CPU's memory this way and no draws is shown at 4:3, with bars at the sides, and the next frame with draws at the game's shape again. Only the 3D is widened for a wide picture (the cameras, above); the movies were stretched across the window before.

### The frame clock
**The clock:** the game times its frames in whole milliseconds of `GetTickCount` (`0x15310`, a jump to XAPI's `0x960B2`, which reads `KeTickCount`).

**The main loop** (`GameLoopInfo::Tick` at `0x13C30`, its outer loop at `0x13FB0`) runs its updates until they have caught up with the time that passed, in one of three modes:
- by default, steps of up to 16 ms: a pass with *e* ms to catch up on (at most 16) steps *e* + 1, so the game's time ends each pass a millisecond ahead of the clock;
- after eight slow passes, one variable step;
- a fixed 16 ms step.

**Rendering:** the loop then renders once, only if an update ran. Rendering goes through `cRenderEngine` (`0x688D0`, `0x68660`), BeginFrame `0xB0200` and EndFrame `0xB0300`, then `Swap(0)` and `BlockUntilIdle` (`0x1382A9`).

**What bounds the frame rate:**
- Nothing in the game limits it. Only Swap's wait for the vblank bounds it: presentation interval `DEFAULT`, one vblank.
- So at any frame rate the game moves by the time that passed, and the frame-rate settings need only the pacing.
- `QueryPerformanceCounter` is used only by radcore's timers and Pure3D's frame counter.

**Under the settings menu:** the game's clock stands still while the menu is open (`host::game_clock_pause`): the time-stamp counter and `KeTickCount` both leave the menu's time out, so when it closes the game carries on from where it stopped, with nothing to catch up on.

**The frame-rate settings** (the console's, 60, the display's refresh rate, unlimited) are only the pacing in `frame_pacing`, and that is all this game needs: it steps by the time that passed, so above 60 frames a second its updates are shorter and it draws more often. Because each pass ends a millisecond ahead, the next pass's step is exactly the clock's milliseconds since the last (at 60: 16 and 17 in turn; at 144: 6 and 7; at 240: 4 and 5), with no drift and no catch-up stall; the only unevenness is the millisecond clock's own, under a millisecond a frame. A pass less than 2 ms after the last finds the game's time not behind and runs no update, and the loop draws only after an update, so the game draws at most about 500 frames a second; unlimited past that spins on `Tick`. Below 60 (a slow host) each frame runs several steps of up to 16 ms.

**The clock read up to date:** the scheduler's clock thread moves `KeTickCount` on at most once a millisecond, and a host timer wakes it late, so the count the game read could be a millisecond or two old, which at high frame rates would make its steps uneven by as much (at 144 frames a second, where 6 and 7 ms are due). A `before_entry` hook on XAPI's `GetTickCount` (`0x960B2`, `host::sched::refresh_tick_count`) brings it up to the clock's millisecond as the game reads it, never backwards; with virtual time, where the clock's work keeps it exact, it does nothing. `QILIN_FPS=1` prints the frame rate and the spread of the game's clock between frames once a second: headless and unlimited on the development PC the radlogo loop ran at about 340 frames a second with 2–4 ms steps, the front end at about 88 (the PC's own limit there) with 10–15 ms.

## The settings' picture
**Render resolution** (1× to 4× the game's 480 lines, or auto) is the sisters' (Ghoulies 0.38.0): the renderer makes every frame buffer, depth buffer and render target at whole multiples across and down while the game sees its own sizes, so the viewport's clip space lands at the larger size unchanged, and what the game gives in pixels is scaled on the way in: clears (the map's squeezed ones too), scissors, `CopyRects` from the frame into a texture, line widths, point sizes (`kVsPixels`) and the depth bias's slope. Reading a frame back (a lock, `--dump-frames`) averages to the game's size; writing one (the movies' frames, CPU writes) repeats each pixel. A `CopyRects` into part of a frame buffer writes only its rectangles (`write_frame_buffer_rect`), the rest of the frame keeping the render resolution's detail; until round 6 it read the whole frame back at the game's size and wrote all of it again, losing that detail outside the rectangle and waiting for the GPU. The race script's copies (the movies', 1280×480 into the frame) are all whole; `qilin_gfx_tests` checks a rectangle at 1× and 2×. The 2D placement works in the game's pixels before that scale, so it is the same at every resolution. Checked headless on the race script at 16:9 and 2× (1920×960): every dumped frame matches 1× but along edges, the HUD, the map, the front end's signs and text in the same places.

**Anisotropic filtering** (2× to 16×) is for the 3D world's textures only: draws `flat_layer` finds 2D (the GUI, the HUD, the movies' and fades' quads, the map) are given samplers without it (`SamplerDesc::anisotropy` 0), so text and sprites are filtered as the console filters them. Checked headless on the race script at 16:9 and 16×: the front end and the race change along the 3D world's receding surfaces (the road's markings, the verges, the trees and the billboard; up to 0.6 in mean pixel difference in the race), not in the 2D. Off, the samplers are the console's and the frames are 0.2.0's.

SMAA 1x and FSR 1 run on the frame as the sisters' do, at presentation (`gfx/renderer.cpp`). Checked headless with `QILIN_DUMP_SHOWN` (`docs/runtime.md`) on the main menu (frame 1800 of the race script): SMAA changes 6.4% of the frame's pixels, all along edges (the sign's lettering, the wire); FSR at 1440×1080 gives clean upscaled edges, its colours in the right order.

The images of SMAA, FSR 1 and FSR 3 (its frame generation's too) are freed at the first present after the option is turned off (`drop_unused_images`; `Counts::picture_images` counts those held); their pipelines stay for the next time.

## FSR 3

AMD FidelityFX Super Resolution 3.1.6's temporal upscaler (`third_party/fsr3`, MIT; the FidelityFX SDK v2.4.0) on the 3D scene, before the HUD (`Picture::fsr3` and `fsr3_ratio`, the settings' `antialiasing = fsr3`, `fsr3_mode = native | quality | balanced | performance` and `fsr3_frame_generation`; off by default, and not with SMAA). Native draws the scene at the render resolution and FSR 3 only anti-aliases it; the others draw it 1.5, 1.7 or 2 times smaller and FSR 3 upscales it to the render resolution.

- **Where the scene is.** The game's side (`d3d.cpp`) ends the frame's scene at the first draw into a frame buffer after its 3D draws that `flat_layer` finds 2D (the GUI and pages, and the race's HUD, 3D in front of a 4:3 camera of its own) or that isn't depth tested, or at the Swap (`Renderer::end_scene`). A draw that tests the stencil doesn't end it (`scene_motion::ends_scene`): the cars' shadows are marked in the stencil and then drawn by a quad across the frame without a depth test, and ending the scene there drew the shadow at two thirds of its size and place in Quality mode, and the pickups' rings, drawn after it, against a depth of the wrong size. A frame after one that ended a scene, with FSR 3 on, draws its scene jittered: every draw into the back buffer has its viewport moved by AMD's Halton (2, 3) offset of the frame (`fsr3_upscale_jitter`; 8 × the ratio² frames a cycle) and, upscaling, made the render size over the ratio in the back buffer's top left, its scissor, clears and copies from the back buffer scaled alike. At the scene's end the renderer makes the motion vectors, runs the upscaler into an RGBA8 image of the back buffer's size and blits it into the back buffer; what's drawn after (the HUD) is drawn as it is, unjittered and whole. A frame of menus or pages alone has no scene and is drawn as it is. Only with a flipped back buffer: a packed (two samples across) back buffer, and a game that composes its frame in a texture (Hit & Run), have no scene.
- **The camera.** The 3D goes through the fixed-function pipeline: its program reads the object's world × view × projection in c0-c3 (`composite_constants`), so the camera is Direct3D's own view and projection transforms. A vertex program whose first four writes of oPos are `dp4` or `dph` of one temporary with four constants in a row has its projection there instead (`camera_matrix_of`). The frame's camera is the one most of its 3D draws use (two players: one of the two views); its projection gives the lens (the field of view and the planes), and the view × projection, with D3D's viewport (c-38, c-37) and the depth's scale, a reprojection of the depth buffer from this frame's screen to last frame's (`host/scene_motion.hpp`, in doubles): the motion of everything that stands still.
- **Motion vectors.** A compute pass (`gfx/fsr3/fsr3_motion.comp`, compiled once by `tools/gen/fsr3_motion_spirv.sh`) writes that reprojection for every pixel, unjittered, into an RG16F image: last frame's position less this one's, in render pixels, as FSR 3 takes it.
- **Per-draw motion.** The game's side keeps each 3D draw's vertex constants by the draw (its program, primitive, vertex and index counts, indices, first arena vertex and first texture, and how many such draws came before it in the frame), and a draw whose position constants differ from last frame's at the same draw (`scene_motion::position_constants`: the composite c0-c3 for the fixed-function pipeline, those oPos depends on for a program, all of them for a program's a0, less a program's projection rows and the screen's) carries last frame's (`DrawCmd::vs_uniforms_before`). The renderer keeps such draws of the scene and, after the camera's pass, draws them again into the motion image with their program run on both sets (`nv2a::motion_vertex_program`, `gfx/fsr3/fsr3_object_motion.frag`): placed and depth tested as the draw was (same viewport, jitter and bias, less-or-equal against the scene's depth, nothing written to it), each pixel gets last frame's place less this one's. The composite holds the view, so with the camera moving nearly every 3D draw is drawn again. A draw the scene's submission didn't hold, or seen for the first time, keeps the reprojection's.
- **History.** It starts afresh on the first frame of a scene, when the sizes change, when there's no camera found, and when the reprojection carries the screen's middle a quarter of its width and more (a cut, or a turn that fast).
- **Frame generation** (`fsr3_frame_generation = on`, with FSR 3; `Picture::fsr3_fg`): after a frame FSR 3 upscaled, the upscaler's output is kept as the HUD-free copy, and at the present the whole frame (HUD and all) is copied beside it; FSR 3's optical flow and frame interpolation (`gfx/fsr3/fsr3_fg.cpp`) make the frame halfway between the last one and this one, which is shown first, then this one. With vsync each is shown a refresh. Not after a cut or reset, nor on frames without a scene. Needs a window (headless runs make none). Off by default; `QILIN_GPU_STATS=1` counts the frames made.
- **Limits.** Upscaling, a 3D draw after the scene's end is drawn whole against the smaller scene's depth. `QILIN_FSR3_TRACE=1` prints each frame's camera matrices, the lens, cuts and how many draws moved on their own.

## The renderer, kept in step with the sisters
`recomp/runtime/gfx/` came from Barbie 0.17.1, whose renderer was GBTGhoulies' 0.41.2. Round 4 brought over Ghoulies' renderer fixes from 0.42 to 0.49 (code only, nothing about its game):
- **Acquire semaphores are a pool of their own** (Ghoulies 0.42.2): each is used again only once the submission that waited on it has finished. With the recording slot's own, an image taken early (`acquire_early`) under one slot and presented from the other, after a flush in between, left the semaphore's wait still queued when its slot next acquired (`VUID-vkAcquireNextImageKHR-semaphore-01779`).
- **A pass after a pass is ordered** (0.48.2): an attachment kept in its layout from one dynamic-rendering pass to the next (and a transfer destination or general image) still gets a barrier, since dynamic rendering has no implicit dependency between passes.
- **The back buffer's depth attachment is the one asked for** (0.48.2): `set_render_target(0, depth)` takes `kDeviceDepth`, another depth target or none, as for a texture target; destroying the attached one detaches it. Direct3D passes the depth attachment selected by the guest.
- **Descriptor rollover before the draw's data** (0.48.1): a draw that started a new submission for its descriptor set (the pool near its end) did so before its vertices, indices and uniforms went into the ring, so they landed in the ring of the slot that draws them. Since round 7 a draw allocates no descriptor set and never starts a submission for one (Binding, below).
- **Textures' memory from shared 16 MB blocks** (0.43.0), first fit, merged back as textures go; one over 4 MB has its own.
- **Mip limits** (0.48.1): `SamplerDesc::min_level` is `D3DTSS_MAXMIPLEVEL` (texture-stage state 7, read by `stage_sampler`).
- **The final combiner's arithmetic** (0.48.1): V1R0_SUM's signed terms cancel before the input mapping, inputs stay unclamped until the final arithmetic (unless `CLAMP_SUM`), and V1R0_SUM and EF_PROD have alpha 0. **`D3DTSS_ALPHAKILL`** per stage (`CombinerSetup::alpha_kill`, from texture-stage state 0xB). Neither changes a pixel of the race script's frames. Vertex programs: `LOG` of 0 and of infinity gives the mantissa 1, `LIT` no specular unless N·H > 0 (0.49.0).
- **Read-back from cached memory** where the GPU offers it, copied out in one pass (0.49.0); `read_front_buffer_full` reads the frame at the render resolution.
- **PNGs deflated** by `gfx/png.cpp` itself, and written on a thread of their own with `write_png_later` (0.49.0).

Kept as they were here: Barbie's two-sided lighting (`two_sided` 2 when the pipeline's front faces are the game's back faces, the front face following the cull mode), RCP and RSQ kept finite, `read_shown`. `qilin_gfx_tests` has Ghoulies' pixel regressions (the two-sided cases set as this Direct3D sets them), and its BC tolerance of 4 that a GTX 1080 Ti needs.

**F9 captures** (Ghoulies 0.42.0, 0.43.4): F9 asks for one (`ui::Menu::take_capture`); `gfx/capture.*` holds its files: for the next 12 frames the draw trace runs into `trace.txt` (every draw of the first frame; of the others those that draw into a texture, sample one the game draws into, or have a depth bias, with their details and the program's first constants), with each frame as shown (`frame_NNNNN.png`, the first four also at the render resolution, `full_NNNNN.png`) and each render target a draw samples as it is then (`swap_n_address.pam`, once for each state, at most 400), packed into `captures/<date-time>.tar` in the data folder. The menu shows where it went for six seconds (`Menu::banner`), and the help line names F9. Direct3D (`capture_step` at each Swap, `trace_line`, `deliver_frame`, the draw trace) starts and ends it and fills it. `QILIN_CAPTURE=N` makes one from swap N without a window (a headless test run has no menu): on the race script at 3000 it gave a 5 MB tar of `trace.txt` (537 draw lines), 12 frames and 4 full-resolution ones, with the dumped frames unchanged. Ghoulies' holding of the game's time step through a capture and its `selftest.txt` script are game-specific there and not taken.

**Speed** (round 4): in the race (`--virtual-time` press script, frames 3300-4200 sampled) the game thread's time in Direct3D and the renderer was, by the profile, mostly `host/d3d.cpp`'s: comparing every texture and vertex run with guest memory once a frame (about 7%), the fixed-function program rebuilt for every draw (7% of the game thread with its heap work), then the driver's per-draw calls (about 6%). The fixed-function program is now built only when its key is new (`fixed_function_program`'s `known`, its key in a reused vector): it left the profile. The texture and vertex comparisons stayed then (round 5 replaced them: What the CPU writes, below). The renderer now binds the ring as the index buffer once per command buffer (indices by `firstIndex`), binds a descriptor set only when it or its offsets change, and copies the combiners' uniform block only when it differs from the last; the frames are byte-identical. Its own share fell about 3%.

**Speed** (round 6): the race's draws were 42% of the game thread's samples (frames 3300-4200), about 550 draws a frame, 98% of them indexed lists or strips, 79% with their vertices in the arena, 64% with the same vertex constants as the draw before and 17% with the same descriptor set. What repeated from draw to draw is now skipped: the last eight combiner set-ups are kept with their keys and shaders (hashing them byte by byte was 2.5-3%), the last vertex program likewise; the vertex format and lighting are worked out once a draw; the vertex shader's slots are read again only when their bytes change; a draw's vertices and indices are built in kept buffers by reference (moving 16 vectors in and out was 2%). Indexed draws hand the renderer the game's own 16-bit indices, the lowest index taken off by `vkCmdDrawIndexed`'s vertex offset (no 32-bit copy, half the bytes into the ring). The maps a draw looks in hash with a multiply rather than the standard library's byte-wise FNV, textures and vertex runs (and the renderer's views) are found through a direct-mapped table in front of their maps, the descriptor sets are in a hash map, and only vertex-buffer bindings that differ are bound again. The draws' share fell from 42% to 37.5% (summed over seven runs of fedccb9 and seven of the change; the PC was shared, so cycle counts varied between 17 and 33 G for the same build and only the shares are worth comparing): about 17% less time in drawing, about 7% of the game thread. What is left there is mostly the driver's per-draw calls (about 9%: a descriptor-set bind and vertex buffers for nearly every draw, the textures changing in 83% of them), which only a different binding model would cut (round 7: Binding, below). The frames are byte-identical, at 16:9 and 2× too, and `QILIN_CHECK_TRACKING=1` passes the race.

## The render thread
`gfx::make_threaded` (`recomp/runtime/gfx/threaded_renderer.cpp`, GBTGhoulies' 0.51.0) runs the renderer on a thread of its own, behind the same interface: the game's thread translates its Direct3D calls and goes on with the game while the render thread records, submits, waits for the GPU's fences and presents. On by default on Windows and Linux, off on Apple's systems (the window's calls belong on the main thread there); `QILIN_RENDER_THREAD=0` turns it off, `=1` on. On Windows the process runs at above-normal priority (`QILIN_PRIORITY=normal` keeps it normal) and the render thread above that.
- **Queued in order:** draws, clears, presents, copies into render targets and between the back and front buffer, frame-buffer writes, texture uploads and frees, arena frees, flushes, the visibility tests' Begin and End, and the picture's settings go into a batch with copies of what they point to (a draw's own vertices, indices, the vertex constants its program reads, the combiners' block). A batch goes every 32 draws and at each present.
- **Answered at once:** texture and target ids are the wrapper's own; the back and front buffer's indices (a flip, the packed display's rotation), the frame count, the resolution scale and the picture are mirrored. `pack_depth` between targets made through it follows from their kinds and sizes; `update_texture` answers true, texels of another shape making the texture again under the same id. Shader code, vertex programs and combiner setups are kept by key for good; the shader translations (`vertex_shader`, `fragment_shader`) run on the caller's thread, the shader cache being under its own lock. A visibility test's result is posted by the render thread once it is done (it asks after each batch with a present), or the renderer's own answer when the render thread is idle; until then it is pending, and `busy` is true while anything is queued.
- **The game's `BlockUntilIdle`** after every Swap doesn't hold up the game's thread through it (`Renderer::block_until_idle`; `finish` without the render thread): with the wait the game's thread waited for the render thread at 4,199 of 4,200 frames of the race script. Nothing the game sees depends on it, as every call that reads the renderer's results waits for the render thread itself. The render thread, when it reaches the call, waits for the GPU to finish everything but the newest submission (`flush_one_behind`): where the GPU is the slower, its queue stays at one frame, not the three its submission slots allow: the picture on screen is then up to two frames fresher than without the wait (the game's thread at most one frame ahead of the render thread, the GPU at most one behind it).
- **Waiting for the render thread:** reading pixels back, `finish`, `copy_between_frame_buffers`, `unpack_depth`, `pack_depth` with the device's depth buffer, the counts, the menu's Vulkan objects, a new resolution or frame-buffer configuration wait until the queue is empty and the render thread idle, then call the renderer on the game's thread. `QILIN_DRAW_STATS=1` prints how often each did.
- **A frame ahead at most** (`QILIN_FRAMES_AHEAD=2` for two, to measure): a present waits until the one before it is done. The menu's overlay draws a copy of each frame's ImGui draw lists, and the menu waits for the last present's overlay only when ImGui has a texture upload in it (`finish_overlay`). `acquire_early` answers false, so frame pacing goes by the clock.
- **The vertex arena** is shared: the game's thread allocates and writes runs while the render thread draws and releases, its bookkeeping under a lock and each attribute's plane made under one by whichever thread first wants it.
- Three submissions are in flight to the GPU by default (`QILIN_GPU_SLOTS=2` for two): with two, Ghoulies' GPU idled between submits and uncapped frame times swung.
- The renderer tests run again through it (`qilin_gfx_tests_threaded`).

## Binding
**What a draw binds** (round 7): two descriptor sets, through one pipeline layout.
- **Set 0, the uniforms:** the vertex block (194 vec4s, 3,104 bytes) for the vertex stage and the combiners' block (33 vec4s) for the fragment stage, as dynamic uniform buffers in the slot's ring. Each slot has one such set, written once at start (its ring never changes), and a draw binds it again only when an offset changes. Each block goes into the ring only when it differs from the last draw's where it matters: the combiners' block in any byte (`put_uniforms`), the vertex block in a vec4 the draw's program reads (`put_vertex_uniforms`: the constants its instructions name, worked out once for each program, all 192 if it indexes by `a0.x`, and the renderer's own two; the others can't change what it draws). Comparing all 3 KB took as long as the copy it saved (MSVC's `memcmp` longer); the comparison is 64-bit words four vec4s at a time (`same_vec4s`), which compilers vectorise.
- **Set 1, the textures:** four combined image samplers for the fragment stage, one set for each combination of views and samplers, kept from frame to frame (`texture_sets_`). A draw finds its combination and binds that set: no `vkAllocateDescriptorSets` or `vkUpdateDescriptorSets` (until round 7 each submission allocated and wrote its own sets from its pool, and emptied them all with it).
  - A set holding a view that is going (`dead_textures_`) leaves the map when its submission is made (`forget_texture_sets`), so a new view given the old one's handle never finds it.
  - Past `Config::descriptor_sets` / 2 combinations (4,096) the map is emptied whole. A set leaving the map may still be read by submissions in flight: it waits with the submission being recorded and is written again only once that is done (`retire`).
  - New sets come from pools of `descriptor_sets` / 8 (1,024; 16 in the tests, so they empty the map and reuse its sets).
  - A stage with no texture holds a 1×1 black, opaque texture, so every descriptor in every set is valid, a set written again included.
- **One call** binds whichever sets differ: 0, 1 or both. A pipeline change keeps them (one layout).
- **Topology at the draw:** pipelines are made for a topology class (points, lines or triangles) and each draw sets its own with `vkCmdSetPrimitiveTopology` (core in Vulkan 1.3; within the class, so `dynamicPrimitiveTopologyUnrestricted` isn't needed). A strip after a list of the same shaders binds no pipeline. The pipeline library's older entries are read into their class and the file written again.
- **Constant attributes** (one vec4 for every vertex) go into the ring only when they change, like the uniform blocks.
- **Vertex buffers** stay bound from draw to draw (Vertex planes, below).

**In the race script** (all 1.23 M draws of its 4,200 frames, front end included):

| | v0.2.1 | round 7 |
|---|---|---|
| pipeline binds | 446 k (36%) | 376 k (31%) |
| uniform blocks bound (new offsets) | every draw | 38% (15% alone, 24% with the textures) |
| texture sets bound | every draw (in the one set) | 81% (58% alone) |
| descriptor sets written | every new combination in every submission | 463 in the whole run |
| vertex blocks copied into the ring | every draw (3.8 GB) | 38% (1.5 GB) |
| vertex-buffer binds | 99% | 99%; 3.0% with the vertex planes (45,965 calls) |
 The frames are byte-identical to v0.2.1's (every 300th, 300-4200) at 4:3 and at 16:9 with 2× resolution and 16× anisotropy, `QILIN_CHECK_TRACKING=1` passes, and the Khronos validation layer (nightly, run headless through the race) reports nothing; `qilin_gfx_tests` checks texture sets made again after their textures go, and the map emptied and its sets reused.

**Measured** on the development PC (GTX 1080 Ti, frames 3300-4200 of the race sampled; four runs of v0.2.1 and four of the change, interleaved, shares of the game thread's samples summed over them): the renderer's `draw` from 16.2% to 15.4%, the driver (`nvoglv64.dll`) from 9.1% to 8.5%, `memcpy`/`memcmp` from 6.3% to 5.2%; the descriptor allocations and writes the driver did inside `draw` (1.3%) are gone. NVIDIA's driver binds sets cheaply: what is left of its share is mostly pipeline binds (about 3.5%), then vertex buffers and the draws themselves. The gain is meant more for drivers whose binds cost more, the Pi's above all (below).

**Why one path for every device.** The layout uses only what every Vulkan 1.3 device has: two bound sets (the minimum is 4), four samplers in a stage (16), two dynamic uniform buffers in a set (8), a 3 KB uniform range (16 KB), offsets aligned as `minUniformBufferOffsetAlignment` says (at most 256). What the devices report (Mesa `main` and MoltenVK `main`, read December 2026; vulkan.gpuinfo.org's reports couldn't be read, so none of the Pi's values is confirmed there):

| | Raspberry Pi 4 and 5 (Mesa V3DV, V3D 4.2 and 7.1) | MoltenVK (macOS) | Vulkan 1.3's minimum |
|---|---|---|---|
| samplers / sampled images a stage | 24 / 16 | 16 / 96-128 (256 with tier-2 argument buffers) | 16 / 16 |
| uniform buffers a stage; dynamic ones a set | 16; 8 | 31; per stage × 5 | 12; 8 |
| bound sets | 16 | 16 | 4 |
| push constants | 128 bytes (Mesa 24.0-26.1), 256 from 26.2 | 4,096 | 128 |
| uniform buffer range; offset alignment | 1 GB; 32 | 64 KB (4 GB on Apple GPUs); 256 on Intel/AMD Macs, 16 on Apple GPUs | 16 KB; at most 256 |
| descriptor indexing | **no** (none of its features, extension not offered) | yes where Metal has texture and sampler arrays | optional |
| `VK_KHR_push_descriptor` | **no** (in no Mesa release) | yes | optional |
| Vulkan 1.3 | since Mesa 24.3 (Pi 4 and 5) | since MoltenVK 1.3.0 (a portability subset) | |

Sources: Mesa's `src/broadcom/vulkan/v3dv_device.c` (limits, features, extensions), `src/broadcom/common/v3d_limits.h`, `docs/features.txt` and the 24.3.0 release notes (https://docs.mesa3d.org/relnotes/24.3.0.html, "Expose Vulkan 1.3 on v3dv, both rpi4 and rpi5", merge request 29476); MoltenVK's `MoltenVK/MoltenVK/GPUObjects/MVKDevice.mm`, `MVKExtensions.def` and `Docs/Whats_New.md`; the Vulkan specification's "Required Limits" table (`chapters/limits.adoc`). Others, from Mesa's sources: Turnip (Adreno) has push descriptors and descriptor indexing, 256 bytes of push constants, a 64-byte uniform alignment; PanVK (Mali) has push descriptors, descriptor indexing only from Valhall (v9), 16-byte alignment. ARM's and Qualcomm's own drivers weren't checked.

**What the Pi's driver does with a bind** (Mesa `src/broadcom/vulkan/v3dv_cmd_buffer.c`, `v3dv_uniforms.c`, `src/broadcom/compiler/nir_to_vir.c`): binding the same set with the same dynamic offsets is nothing; any other bind marks every stage its set's layout names, and at the next draw V3DV writes that stage's whole uniform stream again (the fragment shader once, the vertex shader twice, its binning and rendering variants), the uniform buffers' addresses with their dynamic offsets among its entries. A pipeline change does the same. So on the Pi a draw that changes only its textures now writes the fragment stream alone (the texture set is the fragment stage's), and the vertex streams are written again only when the vertex block or the pipeline changes, where before every draw wrote all three. Uniform-buffer reads with a uniform offset are `ldunifa` (sequential uniform loads), not texture-unit lookups; storage buffers are read the same way only when read-only with a uniform offset, otherwise through the texture unit, so they are no gain there.

**Not taken:** descriptor indexing (one array of every texture, a push constant choosing) and push descriptors would replace the texture set's bind on desktop drivers, but the Pi has neither, so that would be a second path never run where speed matters most; the set binds left (about 0.9% of the game thread on the GTX 1080 Ti before round 7, less now) aren't worth it. Until the vertex planes (below) the vertex buffers were bound for nearly every draw: each vertex run kept its attributes one after another in the arena at offsets of their own, so a draw of another run bound them again.

### Vertex planes
Each vertex attribute has a plane: a buffer of its own, made when the attribute is first drawn with (`plane`), a vec4 float for every vertex index. A draw's attributes all sit at one vertex index in their planes, so binding n stays at plane n's start and the draw names its vertices by `firstVertex` (`vkCmdDraw`) or `vertexOffset` (`vkCmdDrawIndexed`, the 16-bit indices' lowest still taken off as before).
- **Indices:** the first are the arena's (`arena_vertices_`, by the GPU's device-local memory: 524,288 below 4 GB and on GPUs that share the system's memory, 1,048,576 from 4 GB, 2,097,152 from 8 GB, as GBTGhoulies sizes it): runs the game draws again (`host/d3d.cpp`, `stream_from_arena`: a run of 16 or more vertices from a vertex buffer, let in once it's drawn in a second frame; until then it's converted for each draw, `run_candidates`) are converted once into every plane they feed at the index `arena_alloc` gives them, first fit, counted in vertices. Then each of the three submission slots (two with `QILIN_GPU_SLOTS=2`) has 262,144 (`kSlotVertices`; 65,536 until GBTGhoulies' self test took 8,000 extra submissions with it) for draws' own vertices (immediate mode, small draws, streams that keep changing), used from the start again with the slot. A draw of more than its slot has left takes arena vertices given back at once (they free with its submission); with none free, the next submission starts (`next_submission`); one of more than 262,144 that finds no room in the arena stops the runtime, named.
- **Made ahead:** `Config::vertex_planes` names the attributes a game is known to draw with; a thread makes their planes as the renderer starts. (Making one touches all its memory, 46 MB with the largest arena, and Hit & Run's first 3D scene brought three in one frame, which took 78 to 142 ms.) Any other is made when first drawn with.
- **Bindings:** only bindings that differ from the draw before are bound, one `vkCmdBindVertexBuffers` for each run of them. A draw whose attributes are at different indices (streams from two runs, which the race doesn't draw) binds each at its distance past the lowest. Constant attributes stay at instance rate in the ring.
- **A new plane's memory** is up to 42 MB the system hands over page by page as it is first touched. A thread of its own reads through it (`Plane`), so a draw doesn't wait: cleared whole under the renderer's lock, planes made as the first menu and the first scene came up held single frames for 50 to 80 ms.
- **Freed vertices** join the submission being recorded and become free when it is done, also across a `wait_idle` while recording (resolution changes), which before released the slot's frees early.
- **Memory:** a plane is 20 MB with the smallest arena (1,310,720 vec4s); the race draws with six (120 MB; 60 MB with the earlier 65,536-vertex slots, where the arena was one 64 MB buffer packed run by run). Until round 7 the arena had 1,048,576 vertices (planes of 18 MB, 108 MB in the race), of which the race used at most about 702,000; at 524,288 (for the Raspberry Pi's memory) the race fills it, and the runs that find no room are converted for their draw alone, which draws the same pixels: the race script's frames 2100 and 4200 are byte-identical with either size. Plane memory is device-local where the CPU can write it (a heap of 256 MB or more, as the arena's was), else host memory.
- **Formats and limits:** every attribute stays R32G32B32A32_SFLOAT at stride 16 and offset 0, converted on the CPU: of the NV2A's packed formats, S1's shorts normalised as (2s+1)/65535 have no Vulkan format (SNORM maps -32768 and -32767 alike and 0 to 0), CMP's 11-11-10 none at all, and S32K only as SSCALED, which vertex input needn't support; one path for all keeps the planes one format. Binding offsets are multiples of 16 (MoltenVK asks for 4), strides 16 (`maxVertexInputBindingStride` is at least 2,048), offsets 0 (`maxVertexInputAttributeOffset` at least 2,047), and every vertex index below 700,000, far under the 2^24 the least of devices' `maxDrawIndexedIndexValue` is. `vertexOffset` may be negative (the 16-bit indices' base), as Vulkan allows.
- **Counts:** `QILIN_DRAW_STATS=1` prints the renderer's counts every 300 frames (`Renderer::counts`): draws, pipeline, set and vertex-buffer binds, the arena's peak, planes, and how often a draw's own vertices went into the arena or waited for a submission (0 and 0 in the race).
- **Tests:** `qilin_gfx_tests` draws two arena runs by their first vertex with the bindings left alone, mixed with draws' own vertices, 16-bit indices with a negative base, a draw of more than a slot, draws after the arena is full (a new submission), and 192 draws of 1,500 vertices each in one submission, alternating own vertices with an arena run freed after its draw, each checked by its colour.

**Measured** (GTX 1080 Ti, frames 3300-4200 of the race sampled, 4:3; three runs of main 04a0521 and two of the change, interleaved, shares of the game thread's samples summed over them): the renderer's `draw` from 16.3% to 13.8%, its `record_draw` from 7.6% to 6.0%, the driver (`nvoglv64.dll`) from 7.9% to 6.7%; cycles on the game thread from 13.8 G to 13.3 G a run. That includes the same round's last-pipeline and last-sampler shortcuts (`found_`, `picked_`: `pipeline` from 1.5% to 0.8%). The pipeline binds left (31% of draws) are what the draws ask for: counted by what differs from the pipeline before, about 8 in 10 change the vertex program or the combiners together with the vertex inputs or the blending, most of the rest the shaders alone; none is two keys with the same SPIR-V, and the 3% that differ only in blending would need `extendedDynamicState3`, which Vulkan 1.3 doesn't require.

**Frames:** byte-identical to 43df73d's (main 04a0521 with the flat-draw fix) every 300th frame, 300-4200, at 4:3 and at 16:9 with 2× resolution and 16× anisotropy, also with an arena of half the size; `QILIN_CHECK_TRACKING=1` passes the race and the validation layer reports nothing over it or `qilin_gfx_tests`. It had reported, on 04a0521 too, 10 indexed draws during the race's loading with no index buffer bound: a command buffer's first draw forgot the vertex buffers bound before but not the index buffer, so after a first draw without indices the ring counted as bound in a command buffer of the same slot. The first draw now forgets it too (68eea6a), and `qilin_gfx_tests` draws that order in each slot. Against 04a0521 itself frames 1800, 2100 and 3000 differ: 04a0521 read a flat draw's extent from the positions of the draw before when the draw's own were in the arena; 43df73d's frames are those of 04a0521 with `QILIN_NO_VERTEX_CACHE=1`, which never takes that path.

## What the CPU writes
Textures and vertex runs are uploaded once and used again while their guest memory is unchanged. Until round 5 every one in use was compared with guest memory once a frame (in the race 6.7% and 5.8% of the game thread). Now `d3d.cpp` compares one again only after the game could have written it, which its own use of Direct3D says (`track_resource`, `texture_since`, `buffer_since`). Nothing watches memory: it is the same on every platform.

**Write events.** Each stamps a generation on the 4 KB pages it covers (a vertex buffer's on the buffer, by its data's address); a texture or vertex run is compared again only when its memory carries a stamp newer than its last comparison, and uploaded again only if the bytes differ.
- Texture and surface locks: `D3DTexture_LockRect`, `D3DCubeTexture_LockRect`, `D3DVolumeTexture_LockBox` and `D3DSurface_LockRect` (lifted) all go through `Lock2DSurface` (`0x15ED00`) or `Lock3DSurface` (`0x15EDA0`), which call `D3D_BlockOnResource` (native) unless the flags have `0x20`. No lock in the game passes it (below). The whole texture, every level and face, is stamped.
- Vertex buffer locks: `D3DVertexBuffer_Lock` is native.
- Destroys: `D3D_DestroyResource` (`0x15DA70`) calls `D3D_BlockOnResource` before it frees the memory; the call's return address (`0x15DA92`, against the locks' `0x15ED16` and `0x15EDBA`) tells them apart.
- `CopyRects` into a surface in guest memory (its CPU copy).
- Index buffers aren't kept (a draw reads its indices), and a palettized texture's key has its palette's entries, read at each use.

**Why that is enough, for this game.** Every Direct3D lock in the executable is in Pure3D's Xbox layer:

| Call | Where | What writes the memory |
|---|---|---|
| `D3DTexture_LockRect` | `0x13B2F3`, Pure3D's texture lock (`0x13B2C0`, slot 15 of its vtable `0x1D4948`) | its callers, between it and its unlock (`0x13B3D0`, slot 16); for a swizzled texture the caller writes a buffer of its own and only the unlock writes the texture (`XGSwizzleRect`) |
| `D3DVolumeTexture_LockBox` | `0x13B33B`, the same lock's volume path | as above (`XGSwizzleBox`) |
| `D3DTexture_LockRect`, `D3DCubeTexture_LockRect` | `0x142FB0`, `0x143922`, `0x141400`, `0x143124` | the same function, filling the lookup texture it has just created |
| `D3DSurface_LockRect` | `0x1384F2` | the movie player's image surface (Bink), only ever copied (`CopyRects`), never a texture |
| `D3DVertexBuffer_Lock` | `0x13B790` | Pure3D's immediate-mode stream (vtable `0x1D49D8`, a ring of 256 vertex buffers): each `BeginPrims` (`0x139650`) locks the next, the caller writes it, and `EndPrims` draws it |
| `D3DVertexBuffer_Lock` | `0x13BB4B`, the prim buffer's lock (vtable `0x1D49E0`, slot 5) | the geometry loader (`0xD25DF` and its neighbours), between it and the unlock (`0x13BBA0`) |
| `D3DPalette_Lock` | `0x13B262`, `0x13B292` | a copy out or in, at once |

Every texture or surface lock passes flags 0 or `0x80`. The callers of Pure3D's texture lock are its texture loader (`0xDB620`, `0xDB6A5`, `0xDB728`, `0xDB866`, `0xDB910`: lock a level, copy it, unlock) and its image-lock helper (`0xBD697`), which the image decoders (`0xBE5E9`, `0xBE7CA`, `0xDF78E`) lock, fill row by row from their stream and unlock in one call; a sweep of the 144 virtual calls through slot 15 (an object read from `+0x10` of the caller's, as a texture's Pure3D object holds it) found no others. So in each case the writes happen between a lock and the resource's next draw, on the thread that draws. That is checked as the game runs, as far as it can be: a lock from another thread leaves that memory compared once a frame until the resource is destroyed, a destroyed resource's memory is compared once a frame until a resource there is locked again (anything may write freed memory), and a draw from a second thread puts everything back to once a frame, with a message.

**What is still compared as before:** the memory those three cases cover (textures once a frame and after a known write event; vertex runs at each draw until they have been the same for 60 frames, then once a frame and after any lock), and textures the GPU draws or copies into and depth surfaces (`targets`, `depth_targets`: tracked by their own memory's write events in the same way now; before, every lock of anything had each hashed again at its next use, which with Hit & Run's scene in a full-size texture was over a megabyte after each moving mesh's lock). The fallback texture path records both swap number and memory epoch so a lock or copy after an earlier draw in the same frame invalidates its cached comparison. Exact resource tracking still avoids comparisons when the resource is known unchanged.

Handing a GPU render target back to guest memory also updates the affected page generations and memory epoch. A pre-existing sampled view of those texels therefore refreshes on its next draw, including when `CopyRects` reads that surface as its source. The write span follows the pitched surface layout without changing its freed or foreign-write classification.

Sampling another header over a color target's backing first materializes its GPU pixels when the guest bytes are unchanged, while retaining the live attachment. Repeated alias sampling reuses that readback until the GPU writes again. A target rebound with a different format, size, or pitch also preserves the old pixels before recreating its view; detected CPU writes take precedence.

The translated shader sidecar keeps its existing file format. A successful save clears only the revision it persisted, so entries added during that save remain pending. Saves are serialized, failed replacements remain eligible for retry, and unchanged snapshots are not written again at shutdown. Reloading a cache path replaces the previous in-memory state, including when the new file is absent or invalid. The headless cache-container checks cover clean saves, duplicate keys, reloads, and retry after a failed replacement.

**Checked:** `QILIN_CHECK_TRACKING=1` compares everything as well and stops, naming the address, at the first texture or vertex run whose memory changed with no write event since its last comparison. The race script ran to frame 4200 under it with no stop. `QILIN_TRACE_LOCKS=1` logs each write event with its thread and the game's return addresses on the stack; in the race script every lock and destroy came from the thread that made the device (one thread draws), texture locks only while loading (frames 1883-2615), and about 11 vertex-buffer locks a frame from the immediate-mode stream. The dumped frames are byte-identical to 0.2.0's; frames 3300-4200 took 13% fewer cycles on the game thread (20.4 G to 17.8 G; identical builds differ by about 5%), `stage_texture` from 6.7% to 1.8% and `stream_from_arena` from 5.8% to 3.0%. A mode or level that draws a texture or vertex run stale would be a lock site or writer the reading above missed: run it with `QILIN_CHECK_TRACKING=1`.

## Pipelines
**The cache:** Vulkan's pipeline cache is `vulkan_pipelines.cache` in the data folder. It is read at start only if its header is the device's (vendor, device, cache UUID) and no longer than the file; one the driver refuses gives an empty cache, saved over it. It is saved five seconds after the last new pipeline, on a thread of its own (round 10: on a cold data folder the synced write had been 5.7% of the game thread in a race, and a hitch), and when the process exits (the runtime ends with `std::exit`, which doesn't destroy the renderer: an `atexit` handler waits for a save under way and saves what is left). A bad or missing file never stops the game.

`translated_shaders.bin` stores the SPIR-V produced from the game's vertex programs and register combiners. The background pipeline worker and live draws share it. The build fingerprints the translators, so translator changes invalidate this file while the saved pipeline library can still supply the original inputs. A missing or damaged file falls back to translation.

**The library:** beside it, `pipeline_library.bin` records what each pipeline was made from (the vertex program and the combiners); a thread makes them all again at start, so a draw finds its pipeline made (the sisters').

**New pipelines:** one no draw has needed before is made on a builder thread (`start_builder`: one for each two processors, four at most), not the game's. The draw that wants it, and every draw after it, are worked out as before (their ring data, descriptor set and dynamic state) and kept (`deferred_`); they are recorded in their order once it is made, at the latest when anything else is recorded (`flush_deferred`, from `end_pass`, `clear` and `submit`). The command buffer holds the same commands in the same order, so the pictures are the same, `--virtual-time` dumps included, and the game runs on meanwhile. From an empty data folder the race script makes 32 pipelines for draws: on the development PC's GTX 1080 Ti the draws waited 9 ms for them in all, against 16 ms when they were made on the draw (its driver compiles quickly; slower drivers gain more). `QILIN_SYNC_PIPELINES=1` makes them on the draw; `QILIN_TRACE_PIPELINES=1` logs each, with the wait.

**New textures' uploads** (`upload_texels`) go in a command buffer of their own that runs ahead of the frame's in the same submission: no draw recorded so far can have the texture, so its place among them doesn't matter. In the frame's own command buffer each upload ended the pass, and with it waited for every pipeline then being made, so a scene's first frame, with a new texture for nearly every draw, made its pipelines one after another. A texture written again (`update_texture`) still goes in its place, after the draws that sampled it.

## The GPU's work a frame (round 10)
One build and one path for every device, the PC and a Raspberry Pi alike, with nothing drawn at a lower resolution or quality: each frame's GPU work made lighter where that leaves every pixel the same. `QILIN_GPU_STATS=1` prints, every 300 frames, the render passes a frame, what their attachments load and store (the memory traffic a tile-based GPU such as the Pi's V3D has for them), why each pass ended, clears inside passes, texture uploads, gamma ramps, depth stored and next cleared unread, and the textures by what fewer channels would hold exactly.

**What a race frame is** (the race script, 4:3 at 1×, frames to 4200): 1.11 passes a frame, nearly all one pass into the back buffer, its colour and depth cleared at the start (colour loaded in 0.11, depth in 0.26); 0.46 MB loaded and 2.73 MB stored a frame, 1.36 MB of it depth; no clears inside passes; 0.11 texture uploads a frame (each of which ends the pass: 462 of them over the run, against 3567 ended by presenting and 633 by the movies' frame writes). At 16:9 and 2×: 2.73 MB loaded and 16.4 MB stored a frame, 8.2 MB of it depth. The game never sets a gamma ramp. Of the 1.36 MB of depth stored a frame, 1.04 MB is cleared by the next frame unread; but the pass that stores it ends at the present, before the next frame shows whether it clears or loads that depth (0.26 a frame load it), so storing it can't be skipped exactly without holding a frame back. Left as it is.

**Textures of fewer channels:** a texture whose texels are grey (R = G = B) is kept as R8, grey with alpha as R8G8, alpha over black as R8, red and green alone (SMAA's area and search tables) as R8G8, each spread back into RGBA by the view's swizzle (`packing_for`, `create_texture`). Each channel is filtered alone, so sampling it gives what sampling the RGBA8 texture gave. In the race 53 of the 89 decoded textures are such (3.6 of their 9.3 MB as RGBA8 become 1.3 MB); on a GPU without BC (the Pi's) every DXT texture is decoded too, and many of those are grey. A sampler's border colour through a swizzle is undefined in core Vulkan, so a draw sampling a packed texture with a border gets an RGBA8 copy, made once from the packed texels kept for it (`unpacked_view`). `qilin_gfx_tests` draws each kind nearest, bilinear and with a border against the same texels as RGBA8: the same bytes.

**SMAA's edges** are R8G8 (all its reads of them take `.rg`): half the bytes the edge pass stores and the weights pass's searches read.

**A damaged cache:** while the driver reads the file, a note (`vulkan_pipelines.cache.reading`) stands beside it. If the note is still there at the next start, the driver crashed on the file: it is left unread and made afresh.

**The window's images:** their format and colour space are chosen again each time the swapchain is made (`device_rules.hpp`), as a move to another screen or HDR can take the one in use away: 8-bit UNORM first, then other UNORM formats, then sRGB. A swapchain the driver refuses is asked for again for up to ten seconds, with those frames unshown.

**Out of video memory:** the spare render targets are freed and the allocation tried again, then an image goes in the computer's own memory. Textures decoded while a level loads are uploaded every 16 MB rather than all at the first present.

**The present pass** is made for the picture's settings (`present_fs`: smooth or sharp, the CRT look or not; made again when they change). Its generic shader ran both the sharp scaling and the CRT look for every window pixel and mixed by settings passed as vertex attributes: 129 SPIR-V instructions and four texture reads a pixel. Sharp and plain it is now 63, smooth 25 (FSR's output, already the shown size, is sampled smooth), with the CRT 125 and 87. Without the CRT the old mix was c + 0 · tv = c, and its clamp had nothing to do on a UNORM texel; sharp, FMix(sharp, plain, 0) is sharp; smooth, the frame at the pixel's own position, which FMix(sharp, plain, 1) is by SPIR-V's definition. Checked on the GTX 1080 Ti against the generic shader in 672 combinations (render scale 1 and 2, smooth, CRT, FSR, SMAA, the three scalings, windows from 640×480 to 2560×1440 and 801×603): every byte the same. `Renderer::read_presented(w, h)` draws the pass into an image of the window's format without a window and reads it back, which made that check possible; `qilin_gfx_tests` uses it.

The gamma ramp's three dependent reads stay, though the ramp is the identity: skipping them is not exact. On the same GPU, 589 of the 672 combinations differ without them, the 1× ones included: the ramp's nearest lookup at (c · 255 + 0.5) / 256 doesn't always land on the texel the swapchain's own rounding of c gives. Found on the way, not changed: with Integer scaling the frame's width is the 4:3 aspect's 1333/1000 of its height, rounded down, so twice 640×480 is drawn 1279 pixels wide, not 1280, and the sharp scaling blends a column in each run of texels.

**The vertex block:** only the vec4s the draw's program reads go into the ring (`put_vertex_uniforms`; 194 vec4s, 3 KB, were copied whenever any read one differed), and the block is used again only if every vec4 the next program reads is among those it holds and the same.

**Texture decoding** (`gfx/texture.cpp`) converts a row at a time with a converter chosen once a level (a template on the format, no switch per texel), a swizzled level's offsets as an x part plus a y part found once a column or row (the bits interleave into places of their own), and the widened 4-, 5- and 6-bit channels from tables. The same bytes as before in 275 cases (every format, 2D, volume, cube, mipmapped, linear, palettized); a 512×512 A8R8G8B8 level 3.4 → 0.5 ms, R5G6B5 3.5 → 0.6, L8 3.4 → 0.4, linear 1.0 → 0.4, DXT1 0.6 → 0.5 (x64, MSVC).

**The combiners and vertex programs** were measured over the race's 20 pipelines (from its `pipeline_library.bin`): after the driver's own linking and dead-code removal, as Mesa's does it, 704 scalar ALU operations and 12 texture reads in all their fragment shaders (35 and at most one texture read each), and the varyings the fragment shaders read are all the vertex shaders write that is used. The driver already drops unused varyings and folds constants; what it can't know (a texture's UNORM range, a stage's texture scale of 1) is a handful of operations a pixel at the game's 640×480, against the present pass's 60-odd at the window's size. Left as they are.

All checked on the race script: the frames at 4:3 and 1×, and at 16:9 and 2× with SMAA and FSR as shown at 2560×1440, byte-identical to 0.2.4's; `QILIN_CHECK_TRACKING=1` passes; the Khronos validation layer reports nothing.

## Texture packs
Ridge Racer 7's (`host/texture_packs.*`, its `TexturePacks` class with Billy Hatcher's name hash), for people who make packs of new textures: `texture_packs` (on by default) draws each PNG file named `<width>x<height>_<hash>.png` in `textures/load` in the data folder, or in folders in it, in its texture's place, at any size; `dump_textures` (off) saves every texture drawn, so named, to `textures/dump`, once a run (a file already there is kept). The menu's Display page has both, and Reload, which reads the load folder again while the game runs.

- **The name:** the texture's size and a hash of what the game gave Direct3D for it, not where it lies: its texels (every level as stored, swizzled or DXT blocks as they are), its Format and Size words, and for a palettized (P8) texture its palette's 256 entries, so one picture under two palettes is two textures. The hash is `pack_bytes_hash` (Billy Hatcher's, four lanes then a full avalanche) folded with the words by `pack_key`: the names are a file format, the same on every system and in every version, and apart from the texture cache's change check (`hash_bytes`), which may change; `qilin_host_tests` holds a fixed value of each.
- **Which textures:** 2D textures the hardware addresses by normalised coordinates, decoded in `stage_texture`. Cube maps, volume textures, linear ones (addressed in texels: a replacement of another size would draw wrong) and the game's render targets are drawn as they are and never dumped.
- **The work off the frame:** hashing happens only while there is something to replace or dump, and only when a texture is decoded (new, or its texels changed), never per draw. The load folder is indexed at the next frame's end after a change of setting or Reload; reading and decoding a PNG, making its mip levels (2x2 averages, where the original has levels and the replacement's sides are powers of two) and writing a dump happen on the packs' own thread, so a frame never waits for the disk: a texture is drawn as the game has it until its replacement is ready, and is then decoded again (`stage_texture` looks again where one was asked for). Decoded replacements already drawn are kept up to 256 MB, the longest unused let go first and read again if needed (`TexturePacks::keep_at_most`). A replacement of another size or format is a new image (`update_texture` refuses it, so the old one is destroyed and a new one made).
- **Movies:** a texture whose texels change three times running within half a second of the change before (a movie's frames) is not dumped again until it rests (Billy Hatcher's rule), so dumping through the Bink movies doesn't write a file a frame.
- **Mistakes in a pack** are said in the log and never stop the game: a file that isn't a PNG (the game's own texture is drawn), two files for one texture (the first is used, both named).
- **Checked** (headless, the race script's presses to the main menu, 1,900 frames, dumping on): 20 textures dumped, the movies' frames not among them, the front end drawn as before. Replacements take the class's path, which `qilin_host_tests` reads back through the worker (Beat the Beat's copy of the same hook draws them).

## Textures not drawn lately
`sweep_textures` (every 128 swaps) destroys a cached texture not drawn for 600 swaps whose memory was written or freed since, and any not drawn for 7,200. They were kept for the whole session, each with its image and a copy of its texels, so every level visited and every step of an animated palette stayed in memory. One drawn again is decoded again, as at its first draw.

## Two players
Their cameras' aspects (8/3, 0.97, 16/15) are widened like the rest. On a 5:3 picture 16/15 widens to exactly 4/3, one player's own aspect and the GUI's screen: an aspect the game's code gives is taken as the game's (`kGameAspects`, `aspect.cpp`), and `flat_layer` tells the GUI's perspective from such a camera by its 90° field of view.

**The HUD in two views:** only the two-player race draws in viewports of exactly half the frame (`0x69B80` sets them; the other users of the view's window setter, `0xB7AC0`, are `0x37825` and `0x900E1`, from a pixel rectangle). Such a viewport this frame or the last (`hud::split_of`) makes the frame a race's, and each flat piece is squeezed, joined into lines and put in its corner within the half it lies in (`hud::player_view`), so both players' corners are treated alike; a piece across both halves is placed in the whole frame. Reasoned from the code and tested on rectangles: no split-screen frame has been looked at since.
