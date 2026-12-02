# Stack Burst — workflow redesign

Status: working proposal, not final product requirements. Baseline: main at [440d620](https://github.com/CharmsMods/Stack/commit/440d620dd2bea9a9507199d249ca47f80d3ce5fa), pushed 2026-12-02 01:33 UTC. Keep this single record current on the draft PR as decisions and implementation evolve.

## Goal

Make the standalone Windows application a focused computational photography workflow around the existing RAW bracketing engine, not a reduced copy of the full Stack editor. Optimize for the image and the user's next decision, while retaining batch work, reusable merge results, optional advanced controls, and standalone/headless compatibility.

## Current code audit

- `src/BurstEngine/Window.cpp` hosts the native window, ImGui/DX11 presentation and tray lifecycle; `WindowView.cpp` dispatches the folder, project and export surfaces. Keep platform hosting separate from workflow presentation.
- `FolderWorkspace.cpp`, `GalleryView*.cpp`, `FolderGalleryCatalog.cpp`: browse RAW files/folders, scope/filter/sort/select, then Find bursts in folder or selection; single-image denoise is a separate operation.
- `WindowProjectRail.cpp`: compact icon/thumbnail rail for Gallery, All exports, Open saved project and project selection. Project status is mostly conveyed by tooltip, small dot or progress strip.
- `WindowSession.{h,cpp}` / `ProjectQueue.cpp`: explicit stable project IDs, compatible-set analysis, ready/queued/analyzing/processing/waiting-for-memory/finished/failed/canceled phases, per-project options, cancellation, background work and completion. Use these owners, not new worker paths. `Selection.h` defines compatible-set results and skipped diagnostics.
- `WindowView.cpp` currently puts merge settings, details, project name and a saved-project view toggle together. Settings combine output formats/destination, reconstruction, model access and uncertain-area review. The gallery footer also holds multiple primary/secondary operations and status. A saved result switches to the look editor early, bypassing that footer, including failure and queue status; a manifest can exist even when a later export failed or was canceled.
- `ReviewPanel.cpp` and `WindowView::DrawReview`: review-only job, then review evidence and per-set marks. Currently embedded in the settings popup. Review is optional and can affect a subsequent merge.
- `Batch.h` / `Batch.cpp`: default DNG, new output folder, adaptive smoothing, smooth-white clipped highlights, optional auto resolution/AI alignment; one admitted set is processed and requested outputs written from the result. The current UI requires at least one format. Do not pretend it already supports merge-without-export.
- `LookEditor.cpp`, `LookEditorControls.cpp`, `LookEditorGraph.cpp`, `LookProject*.cpp`: saved projects, natural/protected highlight looks, curves, light/highlights/local contrast, presets, editable output and SDR/HDR display. The editor already has asynchronous preview and save/export work. Switching preview target is not a remerge.
- `LookProjectSession.cpp`: saved-project history/restore. All exports is a session view, not a comprehensive disk library.

## Proposed flow (for discussion)

1. **Library** — one obvious entry to open a folder, drop captures, or open a saved project. Keep grid/filmstrip, search and selection. Primary action Find bursts, with explicit scope/count; keep single-photo denoise as a secondary path, not a forced burst.
2. **Prepare** — see detected sets as a list with cover, count and readiness; choose a set, inspect its originals and compatibility/skip reasons. Show a small merge summary and progressive disclosure for reconstruction choices. Review uncertain areas should have an explicit destination, not be buried under output settings. Batch action Merge all ready applies the selected settings to every ready set as it does today; make that scope obvious. Do not make review mandatory.
3. **Merge** — queue/progress visible from every workspace; show real stage/detail, per-set progress, waiting-for-memory state, cancellation and retry. Allow continuing to browse or edit other projects. A user should not mistake a valid saved merge with a failed export for a failed merge. No invented percentages or time estimates.
4. **Finish** — image-first result, large preview, compact toolbar (Natural/Protect Highlights, SDR/HDR, comparison when implemented), collapsible controls for tonal and highlight shaping. Originals/outputs remain accessible without discarding the saved result. Reuse the existing look worker and its revision/save/error behavior. Merge again is an explicit new attempt; an edit or export must not silently remerge.
5. **Export** — explicit output intent and destination, clear distinction between scene-linear DNG, edited linear DNG, SDR and HDR deliverables; report exactly which files succeeded. Preserve current initial batch export behavior until the user decides whether to support merge-to-project without automatic output files; that would require coordinated changes beyond presentation.

These are contextual workspaces, not a mandatory wizard. A saved set can reopen directly in Finish, and multiple sets can be prepared/processed/finished simultaneously. Prefer one persistent shell: labeled or expandable navigation/project list; image/capture canvas in the center; contextual inspector on the right; compact action/status area. Collapse inspector on narrow windows. Preserve existing theme/DPI/high-contrast support and keyboard navigation. Compare design ideas before adding decorative effects; keep image area and clarity first.

## Proposed small passes

- First: clearer project identity, summary, explicit Edit look/Project files labels; surface status and background activity in the saved-look path that currently bypasses the gallery footer. No engine behavior changes.
- Next: label navigation, group sets by status or add a project overview, make selection counts and primary action clear; preserve thumbnail virtualization and selection ownership.
- Then: split preparation, optional review and reconstruction settings from output intent; sketch inspector and screen layouts with user before committing major navigation changes.
- Then: improve finish toolbar, hide secondary file/preset actions under contextually appropriate disclosure, display save/preview/export state distinctly; compare/source views and zoom only after confirming supported preview/inspection data and costs.
- Finally: refine spacing, buttons, typography, focus/hover and subtle transitions within existing appearance system. Avoid changing shared Stack styles accidentally.

## Guardrails and open decisions

- Keep original RAW files read-only. No main-branch merges, changes to shared bracketing math/RAW output semantics, worker protocol, model requirements or persistence schema without deliberate scope.
- Keep work and accepted results keyed to project ID, preserve cancellation and tray behavior, and do not infer foreground ownership from completion. Presentation belongs to WindowView and its components; operations belong to WindowSession / LookProject worker and their existing contracts.
- User decisions pending: preferred project list (compact rail vs named sidebar), whether automatic DNG/other output stays on merge or export becomes a later explicit action, how much of the look editor should remain part of Burst, and how advanced evidence/review should be surfaced. The proposal does not settle these.
- Source review only at initial checkpoint; actual Windows rendering/build not available in the chat environment. For small UI changes follow repository testing guidance, inspect affected paths and build Burst when a Windows environment is available (`tools\build\build_stack.ps1 -Product Burst`). Suggested smoke checks: narrow/wide windows at normal and high DPI; multi-RAW folder → ready set; two concurrent sets, cancel/retry/wait; reopen saved set with files and look views; failure or cancellation after a saved result; SDR/HDR view and export; tray/reopen. Do not run full algorithm validation just for local presentation changes.

## Current discussion: startup, Explorer and Gallery (Dec 1)

User explicitly prioritized deciding the startup screen, placement of the Gallery and its display modes, and the location/relationship of Explorer before major layout work.

Verified baseline:
- `WindowView.h` starts on `BurstPage::Folder`; `WindowHost::Run` calls `OpenPaths` and no paths leaves the folder workspace empty. `FolderWorkspace::Draw` shows Open folder, Search, a drop instruction, denoise/model controls, but no populated Gallery on first launch.
- `BrowserPicker.cpp` wraps shared `GalleryFilesystemView::RenderPopup()` for Explorer/open/search. `FolderScopePicker.cpp` is a separate hierarchical popup for narrowing the loaded gallery catalog. They are not currently one persistent panel.
- `GalleryViewState.h` defaults to Grid. `GalleryView.cpp` places the Grid/Filmstrip switch above gallery content, with sort/options/selection count. `GalleryViewLayout.cpp` already gives Filmstrip a large preview above a horizontal strip. Opening one RAW focuses its folder in Filmstrip; multiple RAWs go to set analysis; saved project paths go to the look editor. Preserve these routes unless explicitly changed.
- `LookProjectSession.cpp` restores saved project history asynchronously; startup selection alone should not force a library user into the editor.

Proposal (not yet accepted):
- Launch into Library with Explorer docked on the left (approximately 220–260 logical px initially, resizable/collapsible), Gallery occupying the main right area. Explorer is for locations/folders and navigation; Gallery is for images, selection and preview. Avoid displaying two competing image grids.
- First launch: locations and recent folders if available, empty gallery drop target, direct open-folder action, no drive-wide scan or mandatory project. Returning launch: restore last successfully browsed folder if still accessible, without blocking UI; fallback to empty. Explicit launch paths override startup defaults; tray reopen retains current screen.
- A shared, stable gallery toolbar above the canvas: current folder breadcrumb, Grid/Filmstrip switch, sort/options, thumbnail scale as space permits, and selected/visible capture counts. Grid fills the main canvas; Filmstrip shows a large preview and bottom strip while Explorer stays in the same place. Folder tree selection scopes the gallery, and a single Include subfolders control clearly shows scope. Keep gallery selection semantics and async catalog/thumbnail workers intact.
- Distinguish Library/Projects/Exports with labeled workspace navigation; don't commit to an additional persistent project rail until the layout is approved. Prefer a single left sidebar that can change content or collapse instead of permanently sacrificing photo space to multiple rails.
- Explorer integration needs a supported embedded presentation of the existing shared browser or a dedicated Burst view of its supported services; do not simply call RenderPopup inside a child or fork shared search/file enumeration. Inspect shared browser contracts before implementation and do not change main Stack inadvertently.
- Open decisions: Explorer fixed left vs hideable, startup restore vs empty every time, and whether Projects shares the Explorer sidebar or stays in a narrow separate rail. Discuss wireframe with user before changing startup/navigation architecture.

## Checkpoint

- [x] Locate latest main and inspect relevant UI, session, settings, review, look and build/guidance sources.
- [x] Record proposed workflow and prioritized incremental passes.
- [x] First localized UI pass: project title/summary above actions, Edit look/Project files wording, saved-look job status/warning and background counts. Commit 3a43ae7; PR diff reviewed, Windows build/visual check pending.
- [ ] Decide startup, Explorer/Gallery placement and project navigation with user; overall flow remains provisional.
- [ ] Build and visually validate on Windows when available; record gaps explicitly.
