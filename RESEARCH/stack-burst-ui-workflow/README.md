# Stack Burst gallery workflow

## Implementation history

Draft PR #13 supplied the starting history through `47eb3c52`, including the project identity and saved-look job-status improvements. The Windows build was verified with the implementation through `844ada86`. The user subsequently chose a single main-branch workflow for the local checkout and GitHub. Main includes the full development history through `fac5fb2f`.

## Browsing and selection

- An ordinary launch restores the last browsed folder and the last Grid or Filmstrip choice. A saved subfolder from an older version becomes the actual browsed folder. The layout and folder are saved independently, including when multiple Burst windows are open. An unavailable location opens an empty Gallery in the saved layout.
- **Explorer…** opens a centered folder window over the Gallery. Ctrl+F opens it with folder search focused. It reuses Stack's folder tree, address field and history. Choosing a directory immediately loads its original RAW captures into the Gallery and keeps Explorer open for further navigation. Closing Explorer reveals those photos in the current Gallery layout.
- Explorer occupies about 82% of the available width and height when Burst fills the monitor work area. The fraction increases to 96% as the main window shrinks to half the work area's width or height. Gallery starts with Explorer closed.
- The catalog publishes direct entries before reading camera metadata. **Include subfolders** extends that listing. Choosing **This PC** lets the user pick another drive while the last real folder stays in the Gallery.
- The Gallery uses Stack's shared sorting function for capture time, filename, folder, modification time and custom order. Dropping RAW files into a running window opens their containing folder with no preselection. A drop spanning several folders opens the first photo's folder and says so. Explicit command-line and Windows shell selection handoffs keep their existing batch behavior.
- Plain click, Ctrl toggle, Shift range, Ctrl+Shift and Ctrl+A use the active order. Pressing an already selected card holds the selection until an ordinary release or the drag threshold. The grid also supports background marquee and edge scrolling. The selected count represents individual captures, including selected members of collapsed groups.
- A drag can start on a Grid tile, a Filmstrip thumbnail or the large Filmstrip photo. It captures paths once at the threshold. Up to four already displayed images gather at the pointer with an exact count, including offscreen captures. The drag reuses the displayed textures at thumbnail size. Reduced motion snaps transitions and idle galleries do not schedule animation frames for the action row.
- Five labeled icons appear together during dragging. Their enlarged hit regions remain stationary while the icons rise and brighten. The Group, Merge, Export, New folder and Trash targets have no surrounding toolbar or individual button backgrounds. The clump leaves the hovered label visible and settles on release. Right-click and Shift+F10 expose equivalent selection commands.

## Manual groups

Dropping on another photo or group groups the union without starting a job. The Group icon groups the captured selection. Collapsed cards carry their members, expanded cards expose individual captures, and the context menu offers expansion, collapse, ungrouping and detaching selected members. Custom-order insertion gaps and card edges retain their reorder meaning.

Manual membership uses the existing per-root organization preference and survives sorting and reopening. A view containing only part of a group shows the available members individually. A subfolder opened as its own root has its own organization. Groups previously saved at a parent root are available when browsing that parent with **Include subfolders**. Renaming or physically moving a file changes its relative path identity.

## Direct merge

Dropping the photos on **Merge** submits their captured paths through `WindowSession::MergeSelection`. The right-click menu also offers **Merge**. Each request keeps one project ID from preparation through the existing queue and `RunBatch`. The normal path stays in Gallery and uses the options selected in its **Merge settings** tab. The initial defaults write a DNG to a new output folder. Automatic discovery is a separate **Find bursts automatically** command in the selection's context menu.

Explicit preparation reads RAW metadata, checks structural compatibility and calculates file-content identities on the worker. A duplicate, unreadable or incompatible frame blocks the entire request. On review the user can inspect the implicated frame, explicitly remove captures and recheck the remainder, or cancel. A structurally valid advisory also offers merging the complete original set.

The conservative advisory uses a 24-hour separation from a majority clustered within two minutes, or a 24-hour separation corroborated by a twofold focal-length change. Missing metadata and exposure differences alone never trigger this check. The manual path skips image-similarity descriptors and automatic splitting. Batch decoding revalidates identities and source geometry. Reconstruction, highlight recognition, dynamic-range analysis, alignment and processing math retain their existing implementations.

## Projects and editor controls

The sidebar puts the panel toggle first, followed by the Stack logo/menu, Gallery, All exports and open project cards. Folder browsing, Grid and Filmstrip belong to Gallery. An ordinary launch starts with zero open projects. Saved history still supplies export matches and the All exports list. Use the Stack menu to reopen a saved project.

Middle-click targets the project under the pointer. Right-click opens Stack's project menu, including **Open project**, **Close project** and **Force close**. Closing a background project preserves the current project. Closing the displayed project returns to Gallery. Canceling a running job requires confirmation, and its records stay alive until its worker finishes. Pending editor operations and failed saves are handled for the target project. Closing a tab preserves its saved files.

The resizable editor panel sits between the sidebar and the preview. Gallery's **Merge settings** apply to subsequent drops. A saved project's **Edit** tab holds its curve and adjustments. **Look tools** is the temporary home for Natural/Protect Highlights, SDR/HDR display choice, presets and Collect originals. **Merge settings** is available as a separate project tab. Burst shares Stack's panel tab, scroll and resize behavior and keeps the active tab and open state per project within the session.

## Queue admission

The standalone scheduler checks available physical RAM and Windows commit headroom, subtracts active job reservations and requires enough memory for at least the one-worker estimate before starting a merge. It then checks available CPU time and the processing adapter's graphics-memory budget. A waiting job can start with fewer workers. Up to two jobs can overlap when their estimates fit. A request whose minimum exceeds the machine's processing allowance reports that limit.

Unavailable graphics-memory telemetry limits admission to a single graphics reservation. The scheduler samples host capacity on demand and wakes blocked jobs as capacity changes. Getting an estimate to fit cannot guarantee a subsequent driver or system allocation. The existing retry and cancellation paths still apply.

## Export and file organization

- Export opens the existing look-export controls for a matching saved merge. A selection matching multiple saved merges offers a choice. Unmerged originals explain how to produce a result. Known finished files use the existing output interfaces.
- New folder previews the selected paths, count, parent and folder name. Confirmation submits a no-overwrite move on a Burst worker using the shared file organization operations. Trash previews the captured selection and calls the Windows Recycle Bin's recycle-only operation after confirmation. A partial recycle reports its count and stopping path. Catalog refresh follows actual filesystem changes.
- File operations check source identity, protected storage, active work, saved references and Windows file aliases. They refuse physical organization on non-fixed or redirected storage, while another Stack instance may hold private references, or when a known live manifest cannot be inspected. Detached projects outside the browsed catalog, standard output locations and known history cannot be exhaustively discovered.

## Verification

| Focused Windows check | Observed result |
| --- | --- |
| Windows Burst release | `tools/build/build_stack.ps1 -Product Burst` built `build/StackBurst.exe` and the Explorer adapter with the shared editor panel and resource-aware queue. The development shortcut resolves to that executable with no arguments. The executable reported version 1.2.167. Its self-check passed RAW loading, GPU combining and the protocol round trip. |
| Shared Stack controls | The full Windows Release target built and linked `build/Stack.exe` with the shared panel tabs, scrollbar, resize handle and Explorer changes. The rebuilt standalone `StackBurst.exe` launched with a responding main window. |
| In-app Explorer | A headless run against the Release objects entered a real scratch directory in the navigator address field. Enter emitted its path exactly once. The following twelve frames produced no repeat navigation. Closing Explorer stopped its frame requests. |
| Explorer window | At small and maximized host sizes, a click at the same relative margin fell inside and outside Explorer, respectively. Entering a real folder emitted one navigation event and kept Explorer open. Escape, an outside click and leaving Gallery dismissed the popup. |
| Project startup and closing | A disposable profile with saved history and a previous selection opened zero project tabs and retained its exported file. Middle-click and the right-click Close command both targeted the background project while the other project stayed selected. Reopening assigned a new tab ID. Confirmed cancellation retired a busy project after its queue update. |
| Editor and Gallery navigation | An offscreen window opened a saved project from a disposable copy. The editor tabs appeared between the sidebar and preview. Clicking Look tools displayed Presets and Collect originals, and clicking Merge settings displayed output settings. The project editor contained no Gallery layout buttons. Clicking Gallery restored the folder layout controls. |
| Queue admission | A replay using controlled readings and stand-in merge workers held a three-frame job one byte below its one-worker memory estimate, then under CPU saturation and graphics-memory pressure. After capacity returned, two jobs overlapped and a third queued job canceled. A separate check sampled real Windows RAM, commit and CPU counters. |
| Folder contents and sorting | Two direct DNGs were listed before header enrichment. Enabling subfolders added the third, nested DNG. Both folder/filename sort directions matched Stack. Reordering the direct photos preserved the saved position of the hidden nested photo. |
| Dragging in both layouts | The previous build showed the five floating labels when dragging thumbnails in either layout and missed drags from the large Filmstrip photo. The revised Release gallery accepted all three origins. Each gesture held both selected paths, drew all five labels, delivered one Merge containing those two paths and settled back to idle. |
| Manual merge through the public window session and real processing queue | Repeated with the new scheduler and live Windows resource readings. Two independent DNG captures from different folders produced one project, one output DNG and a saved Burst manifest containing both source paths. Adding a differently named duplicate blocked the full request. Canceling that request produced no output. |
| Advisory and automatic discovery | On three Sony NEX-5 files, the manual check flagged only the capture dated weeks apart and retained all three. The shipping `--analyze` command treated the two cross-folder DNG inputs as separate singletons under its existing discovery rules. |
| Gallery worker and selection | Group, combine, expand, reverse sort, reopen, narrow scope, detach and ungroup passed. Picking two members of a collapsed four-photo group returned precisely those paths. A duplicate picker path counted once. A missing path preserved the previous selection. |
| Startup preferences | A disposable portable profile restored its legacy subfolder and Filmstrip before listing. A missing folder kept the view choice. Independent folder and layout writes from two instances survived, and immediate shutdown flushed queued preference changes. |
| File organization | Disposable DNG copies moved to a new folder and one returned from the Windows Recycle Bin with matching SHA-256 hashes. Protected references, an existing destination, an unreadable live manifest and a hard-link alias were refused in focused checks. |

Live pointer feel, icon legibility over photographs, narrow-window/high-DPI rendering, UNC navigation against a live share, interactive review/export dialogs and end-to-end tray behavior await hands-on verification. The scheduling checks did not measure GPU engine utilization or run simultaneous full-photo reconstructions. The file-organization and drag-gesture rows record earlier checks.
