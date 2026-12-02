# Stack Burst gallery workflow

## Implementation history

Draft PR #13 supplied the starting history through `47eb3c52`, including the project identity and saved-look job-status improvements. The Windows build was verified with the implementation through `844ada86`. The user subsequently chose a single main-branch workflow for the local checkout and GitHub. Main includes the full development history through `fac5fb2f`.

## Browsing and selection

- An ordinary launch opens the Gallery. The catalog worker restores the last successfully browsed root, folder scope and Grid or Filmstrip view. An unavailable location opens an empty Gallery. Explicit launch paths take precedence, and reopening the tray window retains its current workspace.
- Explorer and Search remain accessible above the Gallery. The existing folder tree scopes the current catalog. The native launcher and command-line selection routes retain their earlier behavior. Picking or dropping multiple RAWs inside the running application selects them together when the Gallery can represent them. An unrelated selection spanning folders offers an explicit merge or automatic detection without recursively scanning a common drive.
- Plain click, Ctrl toggle, Shift range, Ctrl+Shift and Ctrl+A use the active order. Pressing an already selected card holds the selection until an ordinary release or the drag threshold. The grid also supports background marquee and edge scrolling. The selected count represents individual captures, including selected members of collapsed groups.
- A drag captures its paths once at the threshold. Up to four already visible tile images gather at the pointer with an exact count, including offscreen captures. The drag representation uses borrowed thumbnail leases. The catalog, sort worker, virtualized layouts and DX11 thumbnail cache retain their existing ownership. Drag presentation submits bounded geometry during motion. Reduced motion snaps transitions and idle galleries do not schedule animation frames for the action row.
- Five labeled icons appear together during dragging. Their enlarged hit regions remain stationary while the icons rise and brighten. The Group, Merge, Export, New folder and Trash targets have no surrounding toolbar or individual button backgrounds. The clump leaves the hovered label visible and settles on release. Right-click and Shift+F10 expose equivalent selection commands.

## Manual groups

Dropping on another photo or group groups the union without starting a job. The Group icon groups the captured selection. Collapsed cards carry their members, expanded cards expose individual captures, and the context menu offers expansion, collapse, ungrouping and detaching selected members. Custom-order insertion gaps and card edges retain their reorder meaning.

Manual membership uses the existing per-root organization preference and survives sorting and reopening. A scope containing only part of a group shows the available members individually. An explicitly picked subset stays exact even when its group is collapsed. Groups identify files by relative path. Renaming or physically moving a file changes that identity.

## Direct merge

The floating Merge icon and **Merge selection** submit the same captured paths through `WindowSession::MergeSelection`. Each request keeps one project ID from preparation through the existing queue and `RunBatch`. The normal path stays in Gallery, uses the existing DNG and new output folder defaults, and starts without a confirmation or project-page visit. **Detect bursts** separately invokes the existing automatic discovery over selected or visible photos.

Explicit preparation reads RAW metadata, checks structural compatibility and calculates file-content identities on the worker. A duplicate, unreadable or incompatible frame blocks the entire request. On review the user can inspect the implicated frame, explicitly remove captures and recheck the remainder, or cancel. A structurally valid advisory also offers merging the complete original set.

The conservative advisory uses a 24-hour separation from a majority clustered within two minutes, or a 24-hour separation corroborated by a twofold focal-length change. Missing metadata and exposure differences alone never trigger this check. The manual path skips image-similarity descriptors and automatic splitting. Batch decoding revalidates identities and source geometry. Reconstruction, highlight recognition, dynamic-range analysis, alignment and processing math retain their existing implementations.

## Export and file organization

- Export opens the existing look-export controls for a matching saved merge. A selection matching multiple saved merges offers a choice. Unmerged originals explain how to produce a result. Known finished files use the existing output interfaces.
- New folder previews the selected paths, count, parent and folder name. Confirmation submits a no-overwrite move on a Burst worker using the shared file organization operations. Trash previews the captured selection and calls the Windows Recycle Bin's recycle-only operation after confirmation. A partial recycle reports its count and stopping path. Catalog refresh follows actual filesystem changes.
- File operations check source identity, protected storage, active work, saved references and Windows file aliases. They refuse physical organization on non-fixed or redirected storage, while another Stack instance may hold private references, or when a known live manifest cannot be inspected. Detached projects outside the browsed catalog, standard output locations and known history cannot be exhaustively discovered.

## Verification

| Focused Windows check | Observed result |
| --- | --- |
| Release build using `tools/build/build_stack.ps1 -Product Burst` | Built `build/StackBurst.exe` and the Explorer adapter. |
| Manual merge through the public window session and real processing queue | Two independent DNG captures from different folders produced one project, one output DNG and a saved Burst manifest containing both source paths. Adding a differently named duplicate blocked the full request. Canceling that request produced no output. |
| Advisory and automatic discovery | On three Sony NEX-5 files, the manual check flagged only the capture dated weeks apart and retained all three. The shipping `--analyze` command treated the two cross-folder DNG inputs as separate singletons under its existing discovery rules. |
| Gallery worker and selection | Group, combine, expand, reverse sort, reopen, narrow scope, detach and ungroup passed. Picking two members of a collapsed four-photo group returned precisely those paths. A duplicate picker path counted once. A missing path preserved the previous selection. |
| Startup preferences | An isolated portable catalog restored its folder, scope and Filmstrip. A missing folder yielded an empty Gallery and retained the preferred view. |
| File organization | Disposable DNG copies moved to a new folder and one returned from the Windows Recycle Bin with matching SHA-256 hashes. Protected references, an existing destination, an unreadable live manifest and a hard-link alias were refused in focused checks. |

Live pointer feel, icon legibility over photographs, narrow-window/high-DPI rendering, interactive review/export dialogs and end-to-end tray behavior await hands-on verification. No computer-use tests, reconstruction benchmarks, installer deployment or publishing were part of this pass.
