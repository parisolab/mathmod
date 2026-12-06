# Analysis: Multi-component selection in the 3D viewer

**Status:** Implemented (2026-12) — see §6 for the as-built outline.
**Scope:** Allow several compounds (components) to be selected at the same time from MathMod's 3D viewer.

---

## 1. Goal

Select **multiple** components at once via the viewer. The yellow mesh lines, the shared Colors/Textures Component combo, and the MCP `select_component` action should all reflect the multi-selection — while preserving the current single-select UX and the single-combo constraint (the Colors/Textures page has exactly one Component combo).

---

## 2. Current state (verified in the code)

### 2.1 Viewer picking (single-select)

- `MathMod::mousePressEvent` (`ui_modules/mathmod.cpp`): **Alt+Left-Click** → `pickComponentAt(e->pos())` → `emit componentPicked(hit)`; no rotation drag starts.
- `MathMod::pickComponentAt` (`ui_modules/mathmod.cpp`): builds the ray from the click position through the inverse view–projection matrix (identical to the matrix the surface was rendered with), iterates **every** component (visible only — `ShowParIsoCmp`), uses `selectedComponentTriangleRanges(&LocalScene, g)` for the triangle ranges, and does a double-sided ray–triangle intersection (Möller–Trumbore). **Nearest hit wins**; returns the global index or `UINT_MAX`.
- `MathMod::selectedComponentTriangleRanges` (`ui_modules/mathmod.cpp`): maps the global index → type/local index; returns triangle-index ranges (for CND models: the NoCND / Verify / NotVerify sub-blocks of the type, excluding the border line-loop block; for non-CND: one range per component).
- `main.cpp`: `QObject::connect(drawingopt.MathmodRef, &MathMod::componentPicked, &drawingopt, &DrawingOptions::on_viewerPicked)`.

### 2.2 Selection state and drawing (single)

- `MathMod::m_selectedComponent` (`uint`, `UINT_MAX` = none) — a **global** index across all types (`ui_modules/mathmod.h`).
- `MathMod::drawSelectedComponentLines`: draws the selected component's triangle-mesh edges in a **yellowish** colour (`{1.0, 0.82, 0.15}`, `GL_LEQUAL`, on top of the grid). Early-returns when: nothing is selected / the index is out of range / the component is hidden / no ranges / `wireCount == 0`.
- `MathMod::EnsureWireframeBuffers`: the wire buffer is built when `triangles == 1 || cndDrawn || m_selectedComponent != UINT_MAX` — so the yellow lines are drawn **even with the Triangles mesh visualization off**.
- `DrawingOptions::UpdateScriptEditorAndTreeObject`: clears the selection (`setSelectedComponent(UINT_MAX)`) at the top of every model (re)render — no stale yellow lines survive a new model.

### 2.3 UI side (combos)

- Model Details combos — `IsoComponent` (iso / ParIso iso-side), `ParamComponent` (param-side), `ParamComponent_2` (4D) — are auto-connected to `on_IsoComponent_activated` / `on_ParamComponent_activated` / `on_ParamComponent_2_activated`. Each handler: `UpdateDescription` + `updateShow*` + `setSelectedComponent(globalIndexFor(...))`.
- `globalIndexFor(localIndex, type)` (`ui_modules/drawingoptions.cpp`): ParIso iso side = `NbComponentsType[0] + local`; otherwise `local`.
- `on_viewerPicked(uint globalIndex)` (`ui_modules/drawingoptions.cpp`):
  - stale/out-of-range guard;
  - **toggle-deselect**: a second Alt+Click on the already-selected compound calls `deselectCompoundSelection()` (`setSelectedComponent(UINT_MAX)` + `resetCompoundSelectionCombos()` — the shared Component combo reverts to index 0);
  - otherwise maps global → local combo index, routes through the combo-activated flow (description, Show/Hide checkbox, `setSelectedComponent`), then `syncCompoundSelectionCombos(globalIndex)` (sets the shared Colors/Textures **Component** combo + refreshes color sliders + image-texture path label).
- The shared Colors/Textures Component combo is **single-valued** (one combo for colors + image textures).

### 2.4 MCP

- `ui_select_component(name, side?)` → control API action `select_component` → `on_IsoComponent_activated` / `on_ParamComponent_activated` (`ui_modules/uicontrolserver.cpp`). **Replace** semantics (the current selection is replaced).
- `ui_deselect_component` → `deselect_component` action → `deselectCompoundSelection()` (clear all).
- `ui_state` reports the component names (`components`) and the current combo text (`iso_component` / `param_component`) but **not the selection itself** — no `selected_component` / `selected_components` field.

---

## 3. What "multi-component selection" means here

- Several components selected at once: yellow lines drawn for **each** selected component; the combos and MCP reflect the set.
- The Colors/Textures Component combo stays **single-valued** (the user's explicit constraint) — it can show only one component. The natural choice is the **most-recently-selected** component ("primary").
- Toggle-deselect becomes **per component** (Alt+Click on a selected compound removes just that one, not the whole selection).

---

## 4. Approaches

### Approach A — pure toggle (Alt+Click toggles, never replaces)

- Alt+Click on an unselected compound → **add** it; Alt+Click on a selected compound → **remove** just it.
- Pros: minimal change to the pick/draw path; the toggle gesture already exists.
- Cons: **single-select UX is lost** (clicking a new compound can never give you exactly one); no "clear all" gesture except clicking every one off; the combo can only ever show the most-recently-clicked, leaving the other selected components invisible in the UI.

### Approach B — replace-on-click + modifier add/remove (recommended)

- **Alt+Click** on an unselected compound → **replace** the selection with just that compound (today's behavior, unchanged).
- **Ctrl+Alt+Click** (or **Shift+Alt+Click**) on a compound → **add/remove** just that compound from the set (per-component toggle). The hit becomes the primary.
- **Alt+Click** on the selected hit compound → remove just that one (per-component toggle-deselect); when the last one is removed, the shared combo reverts to index 0 (current toggle-deselect behavior).
- Combos show the primary; yellow lines drawn for **every** selected component.
- Pros: preserves the current single-select UX and the one-combo constraint; one extra modifier; per-component toggle gives full control; matches the OS convention (Ctrl-click multi-select); small delta on the existing code paths.
- Cons: two-click pattern for multi-select; needs both a set and a primary concept; more state to keep in sync with resizes/re-renders.

### Approach C — dedicated multi-select list (new UI)

- A checkbox listbox in Model Details / Colors-Textures listing all components.
- Pros: explicit, fully visible.
- Cons: new UI in a tab the user already constrained to "only one Component combo"; duplicates the viewer pick; more code; viewer pick still needs to stay in sync with it.

---

## 5. Recommendation: **Approach B**

It is the smallest change that delivers real multi-selection while keeping the existing UX (Alt+Click = select exactly one, toggle-deselect, yellow lines, combo reflection, MCP replace semantics) intact. Approach A breaks the single-select mental model; Approach C violates the one-combo constraint and duplicates the viewer.

---

## 6. Implementation outline (Approach B)

1. **State** (`ui_modules/mathmod.h`):
   - Replace the single `m_selectedComponent` with a set: `std::vector<bool> m_selectedComponents` (resized in `draw()` next to `ResizeImageTextureComponents`; guarded by the same `totalComponents` loop).
   - Keep a `uint m_selectedComponent` (or a small `selectedComponents()` accessor + `primaryComponent()`) as the **most-recently-selected / primary** index — it is what the combos reflect and what `ui_toggle_component_visibility` acts on.
   - API: `setSelectedComponent(uint)` (replace, as today), `toggleSelectedComponent(uint)` (add/remove), `clearSelection()` (set to none), `selectedComponents()` (set + primary).
2. **Picking** — unchanged (`pickComponentAt` returns the nearest hit); the modifier is read in `mousePressEvent`.
3. **`mousePressEvent`**: Alt+Click → replace (or per-component toggle-deselect when the hit is already in the set); Ctrl+Alt+Click → toggle the hit in the set; `emit componentPicked(hit, additive)` (or a second signal / a bool argument).
4. **`drawSelectedComponentLines`**: iterate the set; draw yellow lines for each selected component (skip hidden ones; skip empty ranges); early-return if none visible.
5. **`EnsureWireframeBuffers`**: wireActive condition → `!m_selectedComponents.empty()` (any selection, not just the primary).
6. **`UpdateScriptEditorAndTreeObject`**: clear the whole selection on every model (re)render (current behavior).
7. **`on_viewerPicked`** (`drawingoptions.cpp`):
   - stale/out-of-range guard (unchanged);
   - if additive (Ctrl held): toggle the hit; set primary to the hit when added; route combo reflection through the existing `syncCompoundSelectionCombos(primary)` + `updateShow*`;
   - else: current flow — replace, route through the combo-activated handlers;
   - per-component toggle-deselect: Alt+Click on a selected hit removes just it (keep others); if it was the last one, revert the combo to index 0 (current toggle-deselect behavior).
8. **MCP** (`mcp_server/mathmod_ui_mcp.py` + `uicontrolserver.cpp`):
   - `ui_select_component(name, side?, mode?)` — optional `mode` = `replace` (default) / `add` / `toggle`;
   - `ui_deselect_component` — clear all (unchanged);
   - new `ui_toggle_component` (or keep it as `mode=toggle` on `ui_select_component`);
   - `ui_state` gains `selected_components` (names/indices of the set) — additive, non-breaking;
   - the `select_component` control-API action gains an optional `mode` param.
9. **Docs/MCP README**: §9.5, the Mouse controls section, and the MCP README (this document) — describe the multi-select semantics and the modifier.

### As-built (2026-12)

- State: `std::vector<char> m_selectedComponents` (source of truth for the yellow lines) + `m_selectedComponent` (primary = most-recently-selected; drives the combos). `MathMod::{setSelectedComponent, toggleSelectedComponent, clearSelection, isComponentSelected, selectedComponents, ResizeSelectedComponents}`; `ResizeSelectedComponents` runs in `draw()` next to `ResizeImageTextureComponents`.
- Picking: unchanged; the modifier is read in `mousePressEvent` — Alt+Click (+Ctrl) → `emit componentPicked(hit, additive)`.
- Drawing: `drawSelectedComponentLines` iterates the set (skips hidden/empty); `EnsureWireframeBuffers` builds the wire buffer when **any** compound is selected.
- UI (`drawingoptions.cpp`): `on_viewerPicked(globalIndex, additive)` — Alt+Click on an unselected compound → replace (current flow); Ctrl+Alt+Click or Alt+Click on a selected compound → toggle that compound in the set; combos/description/Show-Hide reflect the primary; `resetCompoundSelectionCombos()` when the selection becomes empty. `selectCompoundWithMode(globalIndex, mode)` (MCP) — `replace` / `add` (no-op when already selected) / `toggle`. `reflectPrimarySelection` (combo + description + Show-Hide + shared Component combo) is shared by both paths; `componentNameForGlobalIndex` resolves a global index to a name for `ui_state`.
- Shared Colors/Textures Component combo (2026-12 update): the combo now opens with the **All** and **Selected** targets (component names start at index 2). `resetCompoundSelectionCombos()` reverts to **All**; `syncCompoundSelectionCombos()` shows the component name for a single selection and **Selected** for a multi-selection; colors (Front/Back) and image-texture Choose/Clear/label resolve the target set via `comboTargetComponents()`; the procedural Texture/Pigment presets apply to the combo target via per-component slots (see `docs/mathmod-scripts-reference.md` §9.6) — applying a preset writes a slot into every component in the target set; the **Clear** button removes the slot from the target components (sticky; only the target set is touched).
- MCP: `ui_select_component(name, side?, mode?)` (default `replace`); `ui_deselect_component` unchanged (clears all); `ui_state.selected_components` (names, global order) added — additive, non-breaking.
- Toggle-deselect: Alt+Click on a selected compound removes just that one (not the whole selection).
- Hidden selected components: kept selected, skipped in the drawing.

---

## 7. Edge cases and risks

- **Hidden selected components**: keep them selected (a user may hide one and expect it to stay selected) but do not draw its lines; or drop them on hide — pick one (recommend: keep selected, skip drawing).
- **Model re-render**: clear the whole selection (current behavior).
- **Component count changes between renders**: resize the set in `draw()` (same as the image-texture slots); stale entries are dropped.
- **Primary vs set**: a component in the set that was never "activated" must not break combo sync — only the primary drives the combos; the set drives the yellow lines.
- **CND models**: the ranges come from the CND block mapping (`selectedComponentTriangleRanges`) — already per-component, so drawing per selected component works unchanged.
- **Visibility of the yellow lines with the grid off**: must still work for every selected component (wire buffer built when any selection exists).
- **`ui_toggle_component_visibility`**: acts on the current component (the combo/primary) — unchanged.
- **Ray-picking cost**: unchanged (nearest hit only); the set is used for drawing, not for picking.
- **Yellow lines color**: same yellow for all selected components (simplest; a per-index tint would be ambiguous).
- **Two-click pattern** for multi-select: acceptable, but should be documented in the Mouse controls section.

---

## 8. Open questions

- Alt+Click on a selected compound in a multi-selection: **remove just that one** (recommended) or clear all (current single-select semantics)?
- Same yellow for all selected components (recommended), or per-index brightness/hue variation?
- MCP: a new optional `mode` param on `ui_select_component` (recommended) or a dedicated `ui_toggle_component` tool?
- Combo reflection: combo = most-recently-selected (recommended), or a "N components selected" hint somewhere on the page?
- Should the MCP `ui_state` report the selection (`selected_components`), and should `ui_deselect_component` stay "clear all" (recommended) or also accept a name to remove one?

---

## 9. Recommendation summary

**Approach B**: Alt+Click = replace (current), Ctrl+Alt+Click = toggle add/remove (per component), Alt+Click on a selected compound = remove just it, yellow lines for every selected component, combo = most-recently-selected, MCP `select_component` gains `mode`, `ui_state` gains `selected_components`.
