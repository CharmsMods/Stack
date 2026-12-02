# Stack Burst gallery workflow

## Implementation history

Draft PR #13 supplied the starting history through `47eb3c52`, including the project identity and saved-look job-status improvements. The Windows build was verified with the implementation through `844ada86`. The user subsequently chose a single main-branch workflow for the local checkout and GitHub. Main includes the full development history through `fac5fb2f`.

## Browsing and selection

- An ordinary launch restores the last browsed folder and the last Grid or Filmstrip choice. A saved subfolder from an older version becomes the actual browsed folder. The layout and folder are saved independently, including when multiple Burst windows are open. An unavailable location opens an empty Gallery in the saved layout.
- The collapsible in-app Explorer uses Stack's folder tree, address, history and folder search. Opening a directory immediately requests its original RAW captures for the adjacent Gallery. Narrow windows place Explorer above the photos. The catalog publishes direct entries before reading camera metadata. **Include subfolders** explicitly extends that listing. Choosing **This PC** lets the user pick another drive while the last real folder stays in the Gallery.
- The Gallery uses Stack's shared sorting function for capture time, filename, folder, modification time and custom order. Dropping RAW files into a running window opens their containing folder with no preselection. A drop spanning several folders opens the first photo's folder and says so. Explicit command-line and Windows shell selection handoffs keep their existing batch behavior.
- Plain click, Ctrl toggle, Shift range, Ctrl+Shift and Ctrl+A use the active order. Pressing an already selected card holds the selection until an ordinary release or the drag threshold. The grid also supports background marquee and edge scrolling. The selected count represents individual captures, including selected members of collapsed groups.
- A drag can start on a Grid tile, a Filmstrip thumbnail or the large Filmstrip photo. It captures paths once at the threshold. Up to four already displayed images gather at the pointer with an exact count, including offscreen captures. The drag reuses the displayed textures at thumbnail size. Reduced motion snaps transitions and idle galleries do not schedule animation frames for the action row.
- Five labeled icons appear together during dragging. Their enlarged hit regions remain stationary while the icons rise and brighten. The Group, Merge, Export, New folder and Trash targets have no surrounding toolbar or individual button backgrounds. The clump leaves the hovered label visible and settles on release. Right-click and Shift+F10 expose equivalent selection commands.

## Manual groups

Dropping on another photo or group groups the union without starting a job. The Group icon groups the captured selection. Collapsed cards carry their members, expanded cards expose individual captures, and the context menu offers expansion, collapse, ungrouping and detaching selected members. Custom-order insertion gaps and card edges retain their reorder meaning.

Manual membership uses the existing per-root organization preference and survives sorting and reopening. A view containing only part of a group shows the available members individually. A subfolder opened as its own root has its own organization. Groups previously saved at a parent root are available when browsing that parent with **Include subfolders**. Renaming or physically moving a file changes its relative path identity.

## Direct merge

Dropping the photos on **Merge** submits their captured paths through `WindowSession::MergeSelection`. The right-click menu also offers **Merge**. Each request keeps one project ID from preparation through the existing queue and `RunBatch`. The normal path stays in Gallery and starts with the existing DNG and new output folder defaults. Automatic discovery is a separate **Find bursts automatically** command in the selection's context menu.

Explicit preparation reads RAW metadata, checks structural compatibility and calculates file-content identities on the worker. A duplicate, unreadable or incompatible frame blocks the entire request. On review the user can inspect the implicated frame, explicitly remove captures and recheck the remainder, or cancel. A structurally valid advisory also offers merging the complete original set.

The conservative advisory uses a 24-hour separation from a majority clustered within two minutes, or a 24-hour separation corroborated by a twofold focal-length change. Missing metadata and exposure differences alone never trigger this check. The manual path skips image-similarity descriptors and automatic splitting. Batch decoding revalidates identities and source geometry. Reconstruction, highlight recognition, dynamic-range analysis, alignment and processing math retain their existing implementations.

## Export and file organization

- Export opens the existing look-export controls for a matching saved merge. A selection matching multiple saved merges offers a choice. Unmerged originals explain how to produce a result. Known finished files use the existing output interfaces.
- New folder previews the selected paths, count, parent and folder name. Confirmation submits a no-overwrite move on a Burst worker using the shared file organization operations. Trash previews the captured selection and calls the Windows Recycle Bin's recycle-only operation after confirmation. A partial recycle reports its count and stopping path. Catalog refresh follows actual filesystem changes.
- File operations check source identity, protected storage, active work, saved references and Windows file aliases. They refuse physical organization on non-fixed or redirected storage, while another Stack instance may hold private references, or when a known live manifest cannot be inspected. Detached projects outside the browsed catalog, standard output locations and known history cannot be exhaustively discovered.

## Verification

| Focused Windows check | Observed result |
| --- | --- |
| Release build using `tools/build/build_stack.ps1 -Product Burst` | Built `build/StackBurst.exe` and the Explorer adapter through `ac395a1e`. The development shortcut resolves directly to that executable with no arguments. Version and runtime self-check commands succeeded. |
| In-app Explorer | A headless run against the Release objects entered a real scratch directory in the navigator address field. Enter emitted its path exactly once. The following twelve frames produced no repeat navigation. Closing Explorer stopped its frame requests. |
| Folder contents and sorting | Two direct DNGs were listed before header enrichment. Enabling subfolders added the third, nested DNG. Both folder/filename sort directions matched Stack. Reordering the direct photos preserved the saved position of the hidden nested photo. |
| Dragging in both layouts | The previous build showed the five floating labels when dragging thumbnails in either layout and missed drags from the large Filmstrip photo. The revised Release gallery accepted all three origins. Each gesture held both selected paths, drew all five labels, delivered one Merge containing those two paths and settled back to idle. |
| Manual merge through the public window session and real processing queue | Two independent DNG captures from different folders produced one project, one output DNG and a saved Burst manifest containing both source paths. Adding a differently named duplicate blocked the full request. Canceling that request produced no output. |
| Advisory and automatic discovery | On three Sony NEX-5 files, the manual check flagged only the capture dated weeks apart and retained all three. The shipping `--analyze` command treated the two cross-folder DNG inputs as separate singletons under its existing discovery rules. |
| Gallery worker and selection | Group, combine, expand, reverse sort, reopen, narrow scope, detach and ungroup passed. Picking two members of a collapsed four-photo group returned precisely those paths. A duplicate picker path counted once. A missing path preserved the previous selection. |
| Startup preferences | A disposable portable profile restored its legacy subfolder and Filmstrip before listing. A missing folder kept the view choice. Independent folder and layout writes from two instances survived, and immediate shutdown flushed queued preference changes. |
| File organization | Disposable DNG copies moved to a new folder and one returned from the Windows Recycle Bin with matching SHA-256 hashes. Protected references, an existing destination, an unreadable live manifest and a hard-link alias were refused in focused checks. |

Live pointer feel, icon legibility over photographs, narrow-window/high-DPI rendering, UNC navigation against a live share, interactive review/export dialogs and end-to-end tray behavior await hands-on verification. The folder and gesture changes were exercised with the production objects through their public interfaces. The merge and file-organization rows record earlier checks.
