# Analysis: Alt + Left-Click compound selection in the 3D viewer

**Status:** Implemented (2026-12) — see §7 for the as-built outline and the follow-up improvements (yellow-line persistence fix, combo reflection, toggle-deselect, mesh lines with the grid off).
**Scope:** Implement *compound/component selection from MathMod's viewer*: `Alt + Left-Click` on a compound in the viewer selects it.

---

## 1. Goal

Clicking a compound (component) in the 3D viewer with `Alt + Left-Click` should select it — the exact same selection the user gets by picking the component in the *Model Details* combos. No new selection semantics, no new UI; reuse the existing flow.

---

## 2. Current state (verified in the code)

### 2.1 No viewer picking exists today

- Mouse handling lives in `MathMod::mousePressEvent` / `mouseMoveEvent` / `mouseReleaseEvent` (`ui_modules/mathmod.cpp:2684-2747`):
  - **Left** button → rotate drag (`btgauche`, `mouseLeftDown`, rotation about an axis perpendicular to the drag vector).
  - **Right** button → zoom drag (`btdroit`, `mouseRightDown`, `cameraDistance`).
  - **Middle** button → pan drag (`btmilieu`, `mouseMiddleDown`, `panX/panY` baked into `matrixViewx` column 3); double-press re-centers.
- `Alt` is never read: `grep -rn "AltModifier"` returns nothing.
- The viewer (`MathMod : QOpenGLWidget`, `ui_modules/mathmod.h:59`) is owned by `DrawingOptions` (`MathmodRef`).

### 2.2 Selection today (all UI-side, no viewer hit-testing)

- Combos in the Model Details page: `IsoComponent` (iso / ParIso iso-side), `ParamComponent` (param-side), `ParamComponent_2` (4D). Qt auto-connects `activated(int)` to `on_IsoComponent_activated` / `on_ParamComponent_activated` / `on_ParamComponent_2_activated` (`ui_modules/drawingoptions.cpp:3935-3977`).
- The activated handlers do:
  1. `UpdateDescription(index, type, CurrentTreestruct)` — sets the static `IndexcurrentComponent` (`drawingoptions.cpp:25`), toggles `LocalScene.IndexCurrentFormula`, fills the description edits (name, Fxyz/Fx/Fy/Fz, bounds, Const/Funct tables), switches the stacked page;
  2. `updateShowIsoCmp(index)` / `updateShowParComp(index)` — syncs the Show/Hide checkbox with `ShowParIsoCmp[globalIndex]`.
- `ShowParIsoCmp` (per-component visibility) is toggled by `on_ShowIsoComp_clicked` / `on_ShowParComp_clicked`.
- `IndexcurrentComponent` drives the per-component color sliders (`red()/green()/blue()`), grid/bounds edits, etc.
- The MCP `select_component` action (`ui_modules/uicontrolserver.cpp:674-757`) reuses this exact flow: find index by name/index in the combos → `win->on_IsoComponent_activated(idx)` / `win->on_ParamComponent_activated(idx)`. **This is the pattern to mirror.**

### 2.3 What the viewer already has for picking

Everything needed is CPU-side and already stored in the scene:

| Needed | Where |
|---|---|
| Mesh vertices/indices | `LocalScene.ArrayNorVer_localPt` (10 floats/vertex: 4 color + 3 normal + 3 position), `LocalScene.PolyIndices_localPt`, `PolyNumber`, `VertxNumber` (`pariso/commun.h:367-375`) |
| Per-component triangle ranges | `componentsinfos.ParisoTriangle[2k]` = triangle element offset, `[2k+1]` = triangle count (`pariso/isosurface/Iso3D.cpp:1646-1647`, `pariso/parametric/Model3D.cpp:2431-2433`) |
| Per-type component counts | `componentsinfos.NbComponentsType[t]` (one entry per type; global component index `g = Σ_{i<t} NbComponentsType[i] + i`) |
| Per-component CND counts | `NbTriangles{NoCND,VerifyCND,NotVerifyCND}_perComp[t][c]` (`pariso/isosurface/Iso3D.cpp:2267-2268`) |
| Visibility | `componentsinfos.ShowParIsoCmp[g]` |
| Current view matrices | `matrixModelViewProjectionx`, `matrixViewx`, `matrixProjectionx` (recomputed every `draw()`) |
| Screen size | `screenWidth`/`screenHeight` (set in `resizeGL`) |

Mesh identity/change trigger: `componentsinfos.Interleave = true` → `draw()` calls `CopyData()` and invalidates the batched wireframe buffers (`wireCount = 0; minTopoCount = 0; minTopoTypeDrawing = 0`, `ui_modules/mathmod.cpp:2360-2373`).

### 2.4 GPU picking infrastructure does not exist

`grabFramebuffer` is used only for screenshots; there is no FBO/picking pass. There is no per-triangle component-id map.

### 2.5 Fill is double-sided

No `glEnable(GL_CULL_FACE)` anywhere (only `glFrontFace(GL_CCW)` in `initializeGL`/`InitSpecularParameters`). The fill renders both front and back faces — picking must be winding-agnostic to match the render.

---

## 3. Feasibility

**Feasible.** Approach A (CPU ray–triangle intersection against the existing mesh) is a small, self-contained change using only existing data structures, no GPU/FBO/readback changes, no per-frame cost. Approach B (GPU picking via FBO + per-component ID colors) is feasible but disproportionate for single clicks.

---

## 4. Approach A (recommended) — CPU ray–triangle intersection

### 4.1 Hook point

`MathMod::mousePressEvent` (`ui_modules/mathmod.cpp:2684`): in the left-button branch, before any rotation state is set, check `e->modifiers() & Qt::AltModifier`. If set:

1. Compute the ray from the click position.
2. Intersect against visible triangles.
3. If a hit → emit a `componentPicked(uint globalIndex)` signal (new) and **return** without starting the rotate drag (`btgauche = 0`, `mouseLeftDown = false`).

Intercepting in `mousePressEvent` (rather than `mouseMoveEvent`/release) keeps the click single-shot and avoids accidental rotation on drags.

### 4.2 Ray from screen point

The viewer already maintains the exact matrices the surface was rendered with. Reuse them:

```
invVP = matrixModelViewProjectionx.inverted()          // P * V
W, H = screenWidth, screenHeight
x_ndc = 2 * px / W - 1
y_ndc = 1 - 2 * py / H        // Qt y-down -> NDC y-up
near = invVP * (x_ndc, y_ndc, -1, 1), perspective-divide
far  = invVP * (x_ndc, y_ndc, +1, 1), perspective-divide
origin = near;  direction = (far - near).normalized()
```

This is exact: `matrixModelViewProjectionx = matrixProjectionx * matrixViewx` is recomputed on every `draw()` (including morph frames), so it is always in sync with what the user sees. No duplicated transform math, no drift.

### 4.3 Triangle → component map (CPU-side, no GPU)

Element array is contiguous (`elementOffset = 3 * triangleIndex`); per-component ranges:

**Non-CND** (`DrawPariso`, non-CND branch): component `g = idx + i` owns triangles
`[ParisoTriangle[2g]/3,  ParisoTriangle[2g]/3 + ParisoTriangle[2g+1])`.

**CND** (`DrawPariso` CND branch, `mathmod.cpp:861-905`): per type `t`, three sub-blocks in order NoCND / VerifyCND / NotVerifyCND (border triangles are drawn as line loops — see §4.6). For component `c` (global `g = idx + c`), with `start = ParisoTriangle[2*idx]` (type element offset):

```
NoCND     triangles: [start/3 + accNo_c,  + perNo_c)      (accNo_c = Σ_{j<c} perNo_j)
VerifyCND triangles: [start/3 + nNo + accVer_c, + perVer_c)
NotVerify triangles: [start/3 + nNo + nVer + accNot_c, + perNot_c)
```

where `nNo = Σ perNo`, `nVer = Σ perVer`, etc. `acc*_c` accumulates over **all** components of the type (hidden ones included — the draw code accumulates over them too, so the ranges stay valid).

Border triangles (type-4 in the reorganization, `Iso3D.cpp:2253-2260`) are **excluded** from fill picking — they are line loops, not fills.

### 4.4 Intersection

Möller–Trumbore per triangle against `ArrayNorVer_localPt` positions (10-float stride, position at offset 7). Track the nearest hit `t > ε`; hidden components (`ShowParIsoCmp[g] == false`) are skipped entirely. Double-sided: accept front and back hits (matches the unculled fill).

Complexity: O(visible triangles) per click — 10⁴–10⁵ triangles ⇒ ~0.1–1 ms. Single click, no per-frame cost, no wireframe/minimal-topology mesh involvement.

### 4.5 Selection side-effect (route through the existing flow)

`DrawingOptions` connects `MathMod::componentPicked(uint)` to a slot. The slot maps the global index → (side, combo index):

- `pariso == false`, single type (iso): iso combo index = `g`; param-side: param combo index = `g`; 4D: `ParamComponent_2` index = `g`.
- `pariso == true` (type 0 = param, type 1 = iso; `NbComponentsType = [param_count, iso_count]`, verified via `ParisoObjectProcess` order and `updateShowIsoCmp`'s `NbComponentsType[0] + index`): iso combo index = `g - NbComponentsType[0]` (when `g >= NbComponentsType[0]`), else param combo index = `g`.

Then it calls exactly what the MCP `select_component` action does: `on_IsoComponent_activated(i)` / `on_ParamComponent_activated(i)`. Result: combo selection, description page, Show/Hide checkbox, `IndexcurrentComponent`, color sliders — all in sync, including with the MCP and the script-editor `IndexCurrentFormula` toggle.

### 4.6 What must NOT be picked

- Border triangles (CND line-loop block) — not filled.
- Wireframe / minimal-topology / grid / axes / plan / bounding box / normals — none of these are part of `PolyIndices_localPt`, so they are naturally ignored by the triangle scan.
- Hidden components — excluded (see §6).

---

## 5. Approach B (alternative, rejected as primary) — GPU picking via FBO

Render the scene once more with per-component ID colors (or a shader that writes the global component index into a spare channel), read back the pixel at the click, decode the component.

**Pros:** matches the render exactly — occlusion, alpha-sorted transparency, wireframe over-draws, morph frames — with zero CPU/geometry math.
**Cons:** needs FBO creation/binding, a second render pass (or a variant shader), readback per click (~10–30 ms latency), frame-buffer state juggling (`glDepthMask`, `glBindTexture`, blend state), and careful handling of the transparency sort. For a single click it is disproportionate.

**Verdict:** keep as fallback only if Approach A mis-picks in practice (e.g. wrong occlusion with heavy transparency). No reason to build it now.

---

## 6. Edge cases & decisions

| Case | Handling |
|---|---|
| Hidden component (`ShowParIsoCmp[g] == false`) | **Exclude from picking** — a component the user cannot see must not be selectable. (Alternative: allow but warn — rejected.) |
| Hidden component drawn as CND block sub-range | Accumulate over all components (same as `DrawPariso`) so ranges stay correct; skip drawing/picking the hidden ones. |
| Transparency sort (back-to-front) | Sorts only *within* per-component ranges (per-component for non-CND; per-component-per-block for CND). Element ranges stay valid → pick at click time, no map invalidation needed. **Verified in `draw()` (mathmod.cpp:2474-2557).** |
| Morph animation (mesh rebuilt every frame) | Rebuild the pick state lazily on mesh change (`componentsinfos.Interleave`, same trigger as `CopyData`) or scan fresh per click; the click always matches the frame on screen. |
| Pariso objects | Type 0 = param, type 1 = iso (verified). Global → (type, local) → combo index mapping as in §4.5. 4D (`Param4D`) is a separate path — route to `ParamComponent_2`; note its flow lacks the Show/Hide sync (pre-existing inconsistency, out of scope). |
| Empty / missing mesh | `PutObjectInsideCubeOk == false` or `PolyNumber == 0` → ignore click (no selection change). |
| Click on axes/plan/wireframe/bounding box | Not part of the scene mesh → no hit → no selection change. |
| Alt+Left-Drag | Intercept at press → rotation never starts; no phantom rotation. |
| Left-double-click / double-tap | No current left-button double-click behavior — no conflict. |
| 4D surfaces | Same draw path (`typedrawing` 0/3); same scan; route to `ParamComponent_2`. |
| RGBA/image-textured fills | Picking is on geometry only — independent of shading. |
| CND border triangles | Excluded from fill picking (line loops). A separate distance-to-line pick can be a future enhancement. |
| Camera pan (`panX/panY`) | Baked into `matrixViewx` column 3 → unprojecting through `matrixModelViewProjectionx` accounts for it automatically. No special handling. |
| Pinch / zoom / rotate during a click | No; single click, no gesture interplay. |

---

## 7. Implementation outline (as built)

1. **`MathMod`** (`ui_modules/mathmod.h` / `.cpp`):
   - `signals: void componentPicked(uint globalIndex);` (MathMod is a `QObject` via `QOpenGLWidget`).
   - `uint pickComponentAt(QPoint pos) const;` — builds the ray from `matrixModelViewProjectionx`, scans the visible components' triangle ranges, returns global index or `UINT_MAX`.
   - In `mousePressEvent`, left branch: if `Alt` → `pickComponentAt` → if hit, emit `componentPicked(g)` and return (no drag state).
   - `setSelectedComponent(uint g)` / `selectedComponent()` + `drawSelectedComponentLines(ObjectProperties*)`: the yellowish mesh lines for the selected compound, drawn from the batched wireframe buffer (`wireVbo`). The wire buffer is built whenever a compound is selected — even with the triangles grid deactivated — and the yellow lines are drawn regardless of the triangles toggle (only the selected compound's lines, never the whole grid).
2. **`DrawingOptions`** (`ui_modules/drawingoptions.h` / `.cpp`):
   - `connect(MathmodRef, &MathMod::componentPicked, this, &DrawingOptions::on_viewerPicked)`.
   - `on_viewerPicked(uint g)`: map `g` → (side, combo index) as in §4.5; call `on_IsoComponent_activated(i)` / `on_ParamComponent_activated(i)` / `on_ParamComponent_2_activated(i)`; then reflect the selection in the shared Colors/Textures Component combo (`syncCompoundSelectionCombos`). **Alt+Click on the already-selected compound toggles the selection off** (`deselectCompoundSelection` — yellow lines disappear, combos revert to index 0).
   - The combo-activated handlers sync the viewer selection via `globalIndexFor(localIndex, type)` (pariso iso side = `NbComponentsType[0] + local`, otherwise local). The initial page build (`UpdateScriptEditorAndTreeObject`) clears the selection, so no stale yellow lines persist after a new model is rendered.
3. **MCP**: `ui_select_component` reuses the same flow; the app's control API additionally exposes `deselect_component` (`ui_deselect_component`) for clearing the selection. Documented in `mcp_server/README.md`.
4. **Docs**: §9.5 in `docs/mathmod-scripts-reference.md` + the Mouse controls section in `documentation/index.html`.

**Follow-up improvements (2026-12):**
- *Yellow lines persisted after a new model was rendered* — fixed by clearing the selection at the top of `UpdateScriptEditorAndTreeObject` (and removing the sync from the initial-page-build path).
- *Viewer selection now appears in the shared Colors/Textures Component combo* — `syncCompoundSelectionCombos()`.
- *Toggle-deselect* — a second Alt+Click on the selected compound clears the selection.
- *Selected compound visible with the triangles grid off* — the wire buffer is built and the yellow lines drawn regardless of the grid toggle.

---

## 8. Recommendation

**Approach A** — CPU ray–triangle intersection at `mousePressEvent`, routed through the existing combo-activated selection flow (identical to MCP `select_component`). It is exact for the current render, costs nothing per frame, needs no GPU/FBO infrastructure, and reuses every piece of existing selection logic — including the MCP path, which means one implementation serves viewer, MCP, and UI simultaneously.
