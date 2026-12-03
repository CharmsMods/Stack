# Building and packaging Stack

Run these commands from the repository root on Windows.

## Build

Use `.\build.cmd` for a direct full-product build. It closes running Stack workers and app instances, configures a private CMake tree in `_workspace/build-tree/stack`, builds the explicit `Stack`, `StackBurst`, and `StackBurstShell` targets with 14 parallel jobs, and places the executables at `build/Stack.exe` and `build/StackBurst.exe`. The native Explorer adapter goes to `build/Stack/App/Runtime/StackBurstShell.dll`. Ordinary builds keep the version unchanged. The script repairs common local tool-path problems. A fresh configure may need network access to fetch C++ dependencies.

To build only the Burst component, use `.\tools\build\build_stack.ps1 -Product Burst`. This selects `StackBurst`, its native shell adapter, and its declared runtime dependencies, without building the full application. Both products use the same engine executable implementation and version. `StackBurst.exe --version` reports its identity and `--self-check` checks the worker runtime. Launching without arguments opens the standalone RAW Gallery. `--selection <manifest>` receives the Explorer selection. Closing the window sends Burst to the tray, where an active job continues and **Exit** quits the app. Stack's worker launch and scripted batch commands run headlessly. Both installer profiles include the native x64 Explorer command (Windows 11: Show more options). Portable ZIPs do not register it. The shell adapter is a separate thin DLL. For scripted checks, wait for this GUI executable and capture its exit code/output explicitly.

The optional graph-routing backend uses the pinned native dependency in `cmake/StackGraphRouting.cmake`. The native canvas currently draws cached endpoint-based cubic wires without submitting obstacle-routing jobs. Full Stack ships the backend's replaceable `Stack/App/Runtime/libavoid.dll`, with corresponding LGPL source and standalone rebuild instructions in `Stack/App/Legal/ThirdParty/LibavoidSource/`. Keep the runtime and source payload together when packaging. The Burst-only product does not require this DLL.

Private in-process Bracketing algorithm diagnostics require a separate CMake tree configured with `-DSTACK_BUILD_BURST_DIAGNOSTICS=ON`. Building its `Stack` target produces `diagnostics/StackBurstDiagnostics.exe` inside that tree, outside the packageable deployment. Normal build scripts explicitly disable this option. The shipping application's `--validate-burst-worker <inputs-folder> <new-output-folder>` is a bounded check of the real process client using two to eight existing RAW captures; it does not need internal algorithm linkage. Follow the repository's validation-scope agreement before running it. `Stack.exe --validate-burst-parity <inputs-folder> <standalone.dng> <new-output-folder> [standalone-report.json]` compares a known burst through the shipping client against every calibrated CFA sample in a standalone DNG. Supply the `measurement` JSON emitted by `StackBurst.exe --batch` to verify source order/settings and retain stage timing/resource evidence. It runs one complete processing job; use only within the agreed validation scope.

For bounded CPU alignment-math checks, build the optional `StackBurstAlignmentTests`,
`StackAlignmentProposalTests` and `StackPyramidVarianceTests` targets, then run
`ctest --test-dir _workspace/build-tree/stack -C Release -L alignment --output-on-failure`.
These exercise native subpixel/closure rules, learned-proposal coordinates and
ownership, and exact pyramid marginal variance. The Windows proposal target also
uses the existing measured-anchor fixture. Alternatively, from an x64 Visual
Studio developer shell, run `tools/tests/run_burst_alignment_checks.ps1` with
`-RepositoryRoot`, `-CheckDirectory`, `-ImGuiDirectory` and `-GlfwDirectory` paths;
the matching GitHub workflow supplies
pinned headers and also compiles the changed integrated owners. These checks use
production mathematical code without running GPU reconstruction or model
inference. They do not establish full-product linking or quality on camera bursts.

Burst reconstruction requires a working OpenGL compute backend. `--self-check` reports `gpuRequired`, `gpuAvailable`, `gpuCombiningAvailable` and `gpuMessage`; failure to initialize the required backend makes the check fail. A `--batch` manifest may omit `captureCombining` or set it to `"auto"`/`"gpu"`; legacy `"cpu"` requests are rejected rather than silently substituted. GPU initialization, shader, verification, resource and execution failures stop the job with diagnostics. CPU decoding, orchestration and scalar verification are still parts of the hybrid algorithm, not replacement GPU backends. Evidence-based selection of original-frame pixels for moving/unsupported regions remains distinct from backend failure. The measurement report records actual GPU tile counts and bounded GPU memory reservation. `Stack.exe --validate-burst-combining-cancellation <inputs-folder> <new-output-folder>` uses two to eight real captures and cancels through the normal client after the first combining tile completes, without running the larger worker-validation suite.

For focused Windows HDR and View Transform checks, run `.\build\Stack.exe --validate-hdr-display` and wait for its exit code as described below. The hidden native window compares the CPU and GPU SDR/HDR finishes, and on an active HDR display exercises native presentation and the compatible transfer path, including interactive compare/readback cadence, unchanged-frame suppression and HDR target retention across a zero-size suspension. Use `--validate-hdr-display --exports <camera-RAW> <new-output-folder>` for the viewport/View proof and native HDR JPEG, PQ PNG, SDR JPEG and SDR PNG exports, including imported-image reopening and SDR declarations. Without `--exports`, supplying those two paths also runs the older Gallery check. That final subcheck still expects ordinary thumbnails to refine to HDR; current Gallery tiles intentionally stay SDR, so report that failure separately from the completed export checks. Use `--validate-hdr-display --renditions <HDR-PNG-or-JPEG> <SDR-base> <new-output-folder>` for a bounded check of an existing edited pair: it verifies the production photo shader and gain-map reconstruction at SDR, intermediate and mastering headroom, then checks the shared imported-PQ finish, tagged SDR JPEG/PNG, JPEG alpha rejection and queue format persistence across preference-owner reload before writing inspection files without changing the inputs. External Photos/Samsung display appearance still requires a separate viewer check. To repeat just the Gallery-to-View handoff on an active HDR display, run `Stack.exe --validate-hdr-gallery <camera-RAW>`. The check reports the display capabilities Windows exposes. Physical panel calibration and other GPU or monitor configurations need separate verification. The optional `StackViewTransformGraphTests` target and `StackRaw.ViewTransformGraph` CTest cover graph editing gestures.

For focused Color Calibration checks, run `.\build\Stack.exe --validate-color-calibration`. Optional RAW paths add real-image checks and write comparison previews to `outputs/validation/color-calibration/`. The first RAW also checks native preview against Editor export. The command uses a hidden graphics context and does not open or edit a user project.

For RAW layer and mask checks, run `Stack.exe --validate-raw-layers <research-output-folder>` from `build/`, or supply its path from the repository root. This uses a hidden graphics context and creates a separate save/reopen project beneath the supplied folder. In PowerShell, use `Start-Process -WindowStyle Hidden -Wait -PassThru` to wait for this GUI executable and read its exit code. The focused model/history/dependency checks are in `_workspace/build-tree/stack/artifacts/StackGraphBehaviorTests.exe --raw-layers-only`. These commands do not test mouse interactions. The same layer checks cover scene-tone math and Detail Contrast settings. For a focused real-RAW tone/detail check, use `Stack.exe --validate-tone-detail <RAW-file> <research-output-folder>`. It compares source-scale detail across preview and native sizes, checks masked native preview against export, and saves two inspection PNGs.

For focused Local EV processing checks, run `Stack.exe --validate-local-ev-exposure-order <cases-json> <output-folder>`. The case manifest is an object keyed by case name with `input.path`, `midtone_rect` and `highlight_rect` fields. Rectangles use normalized upright image coordinates `[left, top, right, bottom]`. The hidden GPU check verifies permanent Exposure-after-Light/protection/automatic-range rules, stable Light input guidance, analytic protected positive gain, uniform negative gain, and save/history behavior. Append `--full-resolution-protection` only when native-resolution SDR/HDR inspection renditions are wanted; it no longer compares retired optional modes.

For focused curve/tonal-slider interactions, run `Stack.exe --validate-tonal-sliders [preview.png]`. It uses a hidden native context with the production fonts/theme and submits the actual curve and slider widgets with glass off and on; an optional output path saves one Local EV/Tone component preview with selective floating-tool glass. It covers point/group gestures, cancellation, lock/amount, exposure, tonal ownership, same-frame graph geometry after authoring edits, and the mode selector's click/drag, release snapping, growth, keyboard and disabled behavior, without opening a user project or measuring image-processing performance. The `--raw-layers-only` model checks also cover owned-point restoration, amounts, undo/redo and current-format persistence.

For shared Liquid Glass controls, run `Stack.exe --validate-side-panel-sliders [preview.png]` (the original command name is retained). This focused hidden-context check uses the production fonts/theme and GlassControls adapter to compare native IDs, hit rectangles and float/integer/logarithmic mapping, then checks dragging/release, disabled input, keyboard/Escape, exact-value entry, button/checkbox/radio actions and unchanged drawing outside the opted-in scope. The optional PNG is one component preview. It does not open a project or establish full-application history behavior or GPU frame cost. The optional **Liquid floating controls (experimental)** Appearance switch now applies only to graph points, slider thumbs and the sliding curve-mode selector inside floating view tools. Its persisted key and off-by-default setting are unchanged. The selector accepts clicks and drags, commits the nearest mode on release, and enlarges during motion. Nearby points may join only within the same graph, while retaining independent editing anchors. The reusable engine and explicit control/surface adapters remain available, but the application does not attach a global glass owner. Sidebar surfaces are visible native panels; floating tools retain transparent backgrounds and native icons and dials. The fixed curve reference is hidden in floating tools; drag-origin curves remain visible. Larger points without center marks and the narrow curve glow are scoped to floating view tools; graph nodes and other plots retain their normal presentation.

For the Liquid Glass material, run `build/Stack.exe --validate-glass-material [output-directory]` from the repository root. The focused hidden OpenGL check reads the frozen test backdrop under `tools/tests/glass`, saves the calibrated reference, clear-water light/mid/dark samples and a frameless floating graph/slider capture. It checks premultiplied composition, overlapping peers retained in linear light until one group encode, zero presence and layer opacity, source feedback rejection, cropped mapping, source-revision reuse, diagonal deformation, background-independent lighting, fractional scale, selective floating-tool isolation, proximity joining/separation, idle topology reuse and stationary allocation. Production uses the v0.3 clear-water shader with broad body reflection disabled, so dark backgrounds do not acquire a gray body veil; edge lighting and refraction remain. Centralized control tuning increases refraction reach by 30% and extends its smoothly joined band through 90% of the optical radius. Floating tonal sliders omit neutral center ticks. The v0.3 motion and shape-placement models use Stack's existing spring solver; a bounded graph-compound extension retains per-point strain, and the original calibrated preset remains available for reference checks. The CMake targets `StackGlass_motion`, `StackGlass_profile`, `StackGlass_frame_contract`, `StackGlass_material_gl` and `StackGlass_presets` build the supplied motion/CPU/binding checks; run them with `ctest --test-dir _workspace/build-tree/stack -C Release -R StackGlass --output-on-failure`. These checks do not establish HDR, detached-window or cross-hardware qualification.


For focused Framing graph checks, run `Stack.exe --validate-node-math-phase6 --framing-only`. This uses a hidden graphics context to check native-resolution ratio crops (including saved width independence and crop zoom), complete-output geometry, settings round-trip, GPU sampling against the CPU reference, and preview/export pixel agreement. It does not test mouse interactions or a complete Queue run on saved photographs.

Use `.\stack-tools.cmd` for the interactive build and release menu. The visible `P` product selector switches between full Stack and Burst only; build and package actions use that selection. Option 3 remains the unsigned installer and ZIP action. More tools contains checks, version editing, and full paths (the existing numeric shortcuts still work). Ordinary build actions do not show a version prompt. At a packaging or explicit version prompt, Enter keeps the current version, `N` selects the next patch, and a typed version selects that version. In option 3, the choice applies only to that package. Use the shared version editor to change the default in [StackVersion.cmake](../cmake/StackVersion.cmake).

For Assets-panel stroke capture checks on an existing RAW image, run `Stack.exe --validate-raw-asset-capture <RAW-file>` from `build/`. This uses the existing RAW interaction setup and a hidden graphics context with document saving disabled. It checks stroke submission, cancellation/undo, two completed native masks with their Gaussian Blur nodes, and edits to both receiving Local EV operations. It omits the Graph backdrop checks performed by `--validate-raw-floating-tools`.

For the View Controls tab, run `Stack.exe --validate-view-controls-panel <output-folder>`. This bounded hidden-context check uses production fonts, registered primary controls and ordinary editor/project commands. It checks idle authored-state stability, numbered instances within/across layers, targeted edits and undo/redo, tab/close/reopen behavior, wheel scrolling without a visible scrollbar, app preference reload and finite/reduced-motion reveal. It saves normal/narrow panel captures plus one scrolled capture under the supplied folder. It does not open a user photograph, test exported pixels, measure frame time, or establish full-application animation feel. The existing `StackGraphBehaviorTests --raw-layers-only` checks include node identity/revision isolation and opt-in editor-state interaction cleanup.

For the existing RAW graph editing checks without the separate shared-curve interaction preflight, run `Stack.exe --validate-raw-graph-canvas`. This hidden-context check disables document saving and covers connection eligibility, creation, deletion, cycle rejection, node opening, and document reload. Add `--keyboard-only` to check keyboard node search, branch and mask insertion, cancellation, canvas cleanup, and undo/redo in isolation. The full `--validate-raw-graph-editing` command retains the shared-curve preflight.

For focused graph interaction/cache checks with `BUILD_TESTING` enabled, build the `StackRawNodeResourceLifetimeTests`, `StackColorWarpCachePolicyTests`, `StackGraphTechnicalFingerprintTests` and `StackGraphViewportAnalysisTests` targets, then run `ctest --test-dir _workspace/build-tree/stack -C Release -R "StackRenderer\.(RawNodeResourceLifetime|ColorWarpCachePolicy|GraphTechnicalFingerprint)|StackEditor\.GraphViewportAnalysis" --output-on-failure`. These CPU checks cover resource-owner release/reuse, policy-sensitive cache keys, unrelated-branch cache stability, and auxiliary scope scheduling/acceptance. The generated lifetime/fingerprint tests use extracted production methods with resource stand-ins; they do not verify actual GPU deletion, full application interactions, image equivalence or frame-time improvements. Full Windows build and real-GPU interaction checks remain separate.

The focused render resource targets are `StackViewportPreviewTests`, `StackViewportSectionResidencyTests`, `StackGpuMemoryBudgetSelectionTests`, `StackRenderWorkerFailureTests` and `StackDenoiseLaunchFailureTests`. They cover native RAM/disk section publication, staged screen/coverage/native demand, display residency, memory admission, cancellation and worker lifetimes. The worker/denoise fixtures use extracted production methods and GPU/model stand-ins; the section store uses real Windows temporary-file I/O.

For default-node preparation and scheduling, build `StackColorWarpCachePolicyTests`, `StackPreparedTonalCurveTests`, `StackColorWarpCloudPreparationTests`, `StackCooperativeGpuSchedulingTests` and `StackCompatibleTransferPolicyTests`. Their CTest names are `StackRenderer.ColorWarpCachePolicy`, `StackRaw.PreparedTonalCurve`, `StackEditor.ColorWarpCloudPreparation`, `StackRenderer.CooperativeGpuScheduling` and `StackHdr.CompatibleTransferPolicy`. These CPU checks cover scalar/prepared color equivalence, ordered selection cache keys, curve sample/tail behavior, exact Local EV no-op admission, cloud ownership/coalescing, actual GPU submission accounting and compatible HDR transfer phases. `StackHdrSurfaceRetentionTests` / `StackHdr.SurfaceRetention` extracts the production HDR begin/accessor and suspended-window pacing bodies to check minimize/restore retention. `StackViewportResultAdoptionTests` / `StackEditor.ViewportResultAdoption` checks extracted production result-currency gates with actual viewport geometry/policy types. These resource fixtures use platform stand-ins and do not validate physical display presentation.

`.github/workflows/render-resource-checks.yml` compiles and runs both groups with MSVC on Windows without launching the application. `tools/tests/run_node_performance_checks.ps1` also syntax-compiles the affected rendering/editor and native HDR translation units using pinned ImGui/GLFW headers and the real generated version header. The standalone compile excludes `AppShell.cpp` and `EditorViewport.cpp`, which depend on generated embedded application assets. The suspended-shell pacing body runs in the extracted retention fixture; the full product build compiles the complete asset-dependent units. These checks do not link the full product, execute hardware shaders or establish interaction/frame-time performance; full product build and hardware profiling remain separate.

## Current Burst engine changes and verification

Standalone Stack Burst saves a `project.burstproject` inside each completed set’s project folder. Open the manifest in Burst to restore the two looks, or pass it directly to `StackBurst.exe`. The adjacent master, preview and capture evidence belong to the project. **Collect originals** includes copies of the referenced RAWs for transfer.

`StackBurst.exe --export-project export.json` renders from an existing set. The JSON accepts `project`, `outputFolder`, `outputFormats`, `bothLooks` and an optional `preset`. Relative paths resolve beside the JSON. Output choices are `dng`, `edited-dng`, `jpeg`, `tiff`, `png`, `hdr-png` and `adaptive-jpeg`. A standard DNG is written once per set. Each finished look gets its own output. The default project export is one adaptive JPEG of the active look. The existing `--worker` process entry point serves the main application.

The current source changes are not a published release. They change HDR
admission and exposure fitting to use decoded layout and registered image evidence
rather than camera/exposure labels. Unresolved captures get a local-alignment retry,
then a documented exclusion instead of an invented metadata gain. It also improves
per-capture highlight-headroom weighting, registration provenance, noise-failure
reporting and cancellation. Shared-guide registration risk now transports motion
covariance into the guide coordinate system, including composed/refined motion;
unavailable derivatives retain source-native risk without rejecting the capture.
Eligible brighter repeated exposures now choose their auxiliary alignment anchor
from comparable native image structure instead of input-order median alone. The
user's output reference and capture membership stay unchanged. Weak/incomparable
evidence retains the median; this is not per-pixel multi-source guide fusion.
GPU stages now fail explicitly rather than silently switching to CPU processing. Decoder CFA, orientation and black/white calibration
are still required; missing information does not create recovered dynamic range.

New exposure brackets use the shared zero-EV Sigmoid display mapper. On the first
accepted merge, manual and automatic bracket projects can initialize a neutral
Tone Curve from the measured highlight range. The editable scene-luminance
points keep midtone exposure fixed. Equal-exposure denoise and previously edited
curves skip this fit. Ordinary tone edits reuse the reconstruction.

Fresh merges retain source-neutral camera-color evidence, uncertainty and
support in the project result sidecar. Tone Curve's optional **Protect color
boundaries** uses it to separate similarly bright regions without treating
unreliable hue shifts as edges. Local EV area masks retain native edges and
qualify their color reliability with the same evidence. Existing tone settings
default to zero color protection; new untouched HDR starting curves enable it
when evidence is available. Reprocess an older bracket to produce this evidence.
The guide is bounded to 512 pixels on its long side. It does not classify objects
or invent missing highlight colors, and standalone exported image files do not
carry the project's auxiliary guidance.

Saved finished results in the current project format retain their saved pixels.
**Explicitly process the bracket again to use the updated engine**; merely opening
it or changing a tone node is not a reconstruction upgrade. Obsolete project
formats are unsupported. Keep the original RAW inputs unchanged.

### Checks completed and remaining limits

- Source-color estimator checks cover 1/2/20 groups, exposure normalization,
  clipping, missing support, model uncertainty and contribution independence.
  Full/auxiliary result round trips preserve color evidence, compressed depth,
  reconstructed native coordinates and proxy ownership. Production OpenGL
  checks cover weak-luminance color edges, confidence holes, texture non-transfer,
  signed RGB, image coverage, mask cache/preview behavior and cancellation.
  These focused checks ran on Mesa llvmpipe; they do not replace Windows builds,
  vendor GPU checks or visual comparisons on representative real RAW brackets.

- SR now applies categorical native-grid support separately from its coarse
  mapping. Actual preparation and scalar/GPU regressions verify interior hard
  rejections at 1x/2x while preserving neighboring valid support, existing corner
  gates, reference cases, partial cells and streamed-mask reuse. Independently
  omitting either scalar or GPU veto makes the targeted regression fail.
  Conditional per-output depth vetoes likewise preserve interior rejections
  between coarse mapping points. Their actual preparation/scalar/GPU tests cover
  global/local masks, 1x/2x, rational boundaries, fixed reference, missing or
  mismatched required masks, cancellation and depth-to-no-depth reuse. These
  checks do not run the depth estimator or establish camera-depth quality; the
  geometric mapping and existing coarse-corner rejection remain unchanged.
- Temporal GPU readback rejects non-finite arithmetic transactionally. An actual
  finite DNG-noise profile that overflows after gain propagation makes the
  regression fail against the former implementation; it is now diagnosed without
  replacing previous groups. Separate
  float-storage validation rejects narrowing overflow before mutation or file
  publication. Controls retain large finite GPU doubles, valid float boundaries,
  signed samples, clipped/unsupported sentinels, cancellation and recovery.

- Fixed-stride reliability lookup now preserves short final Bayer blocks instead
  of stretching their coordinates. Phase 6 storage checks and the actual Burst
  correspondence regression cover partial cells, reference/source extents,
  subpixel boundaries and unsupported coordinates; the previous lookup fails
  the targeted even-dimension case. Temporal noise calibration also preserves
  signed samples until block averaging. Its actual broad-scene regression fails
  with the previous rectified predictor and passes with eligible estimated priors
  and a positive control. This corrects predictor bias, not every ill-conditioned
  read-noise fit or a demonstrated real-camera output improvement.

- Forward/reverse closure now transports source-axis uncertainty into reference
  coordinates and checks each supported one-sided derivative at grid knots.
  Focused Phase 5 controls pass; the actual rotated-field regression fails with
  the previous closure code. Translation/affine controls and native covariance
  ownership are preserved. This does not establish real-capture alignment gains.
- Source variance counts quantization once, including SR and Panorama paths.
  The production SR preparation regression fails before the fix and passes eight
  CFA/profile cases afterward. Actual temporal GPU checks likewise fail before
  rejecting defective origin payloads from fallback noise pilots and pass all
  twelve flag/value controls afterward. Valid/clipped pilots, GPU failure and
  cancellation behavior remain covered. Software-Mesa checks are not Windows or
  hardware-driver qualification, and Panorama end-to-end behavior is unverified.

- Cloud C++17 checks passed for changed engine/editor translation units. Bounded
  executable checks passed for exposure graphs/cohorts, metadata admission, image
  search seeds, calibration fallback/publication, motion/covariance, border/cache
  behavior, noise cancellation and precedence, detail fusion and starting-look math.
  Scalar/noise AddressSanitizer and UndefinedBehaviorSanitizer runs passed; leak
  checking was unavailable in that execution environment.
- All five temporal compute shaders compiled and linked on software Mesa. Actual
  Accumulate/Finish dispatch passed 26 small arithmetic/flag cases. Later-group
  Prepare reset and failure propagation were checked separately. The actual
  temporal GPU wrapper also passed bounded multi-group success, weighted-output,
  disabled-source and late-failure publication checks. GPU executor refusal,
  cancellation and malformed-score checks passed. These are component checks,
  not full spatial-detail, Windows or hardware-driver validation.
  Independent affine-guide GPU fixtures pass at two tile sizes, including border
  and seam probes; singular/missing-guide cases retain valid source support.
  Analytic derivative tests preserve original motion fields bit-for-bit. The
  optional derivative has a measured mapping-only CPU cost; an attempted fused
  reduction that regressed existing evaluation was removed.
- Anchor-ranking checks cover blur/noise, translation/rotation, sparse clipping,
  localized foreground, unavailable evidence and transactional read/cancel errors.
  A real image-calibration/local-alignment/GPU-combining component chain improved
  synthetic strong/modest-blur error, with less averaging in the strong case;
  equal-sharpness controls were unchanged. Sparse optional exposure refits retained
  initial measured gains without new exclusions. This is not full `Process` or
  real-camera validation. Ranking adds I/O: one OS-cache-warm 24 MP, three-candidate
  fixture took about 0.72 s and read about 460 MiB of prepared tiles. Cold-disk cost
  and broad image-quality benefit remain unmeasured.
- Legacy MFD/HDR processor checks confirmed GPU failures and missing executors
  return failure without publishing a CPU replacement; cancellation stays canceled.
  RAW display preprocessing also reports GPU failure instead of CPU retry. Explicit
  CPU reference/interactive algorithms remain distinct primary paths, not recovery.
  Optional SEA-RAFT inference now requires CUDA and rejects older runtime profiles
  before launch. Mocked availability/error policy and syntax checks passed; actual
  CUDA inference and Windows subprocess launch remain unverified.
- A measured pyramid-index optimization regression was removed. Residual-buffer
  reuse reduced allocation calls in one controlled fixture, but timing overlapped.
  Redundant later-group GPU status readbacks and reference staging were removed.
  Operation-scoped exact-layout GPU buffer reuse passed fresh-data, bounded-memory,
  concurrent-worker, cancellation and cleanup-failure checks on software Mesa.
  It reduces allocation calls, not intermediate image transfers or disk caching.
  Non-detail-band sampling and accumulation now share one GPU dispatch, avoiding
  an intermediate observation-buffer write/read. Detail-band neighborhood work
  retains separate dispatches. Original/split/fused synthetic outputs matched on
  software Mesa; bounded dispatch microcases showed no clear regression, but
  exclude uploads, initialization and final readback. The added shader increases
  initialization work: a cache-disabled software-Mesa compile/link comparison
  measured about 20 ms extra (38 ms to 58 ms), excluding context creation. Hardware
  startup and full-pipeline timing remain unmeasured.
  Completed canonicalized group tiles now feed neutral-guide math immediately,
  avoiding one group-cache and one origin-cache read pass. Exact old-loop/cache
  parity and actual tile-driver cancellation/publication checks passed; single
  inputs keep their original GPU doubles. The later guide stage only finalizes
  presentation and ordered histogram reduction. `temporal_groups` now includes
  this guide computation; `group_neutral_guide_worker_seconds` records overlapping
  worker time, while `neutral_guide` measures finalization.
  Group-cache decoding no longer creates a full template Observation tile: a
  512-square, four-group check reduced tracked peak allocation by exactly 20 MiB.
  Decoded source ownership is released before noise/overview scans, and native
  output aliases no longer pin replaced buffers through later depth work.
  Fixed-coordinate and detail-region combining reuse the already loaded origin
  samples when they cover the complete requested region; otherwise cache reads
  remain. Non-local guides avoid an unused halo, and unaligned fixed jobs avoid
  the CPU mapping array. Actual old/new GPU component outputs matched across
  borders, disabled origins and detail cases, with fewer prepared-cache reads.
  Ordinary local alignment retains its original staging: an attempted change
  there regressed bounded timings and was not retained. GPU workspace allocation
  sizes are unchanged, so this does not claim lower VRAM residency.
  Initial preview reblending transfers its disposable measurement vectors instead
  of deep-copying them; interactive reblends still borrow their retained source.
  Exact old/new component and cancellation checks plus UBSan passed. One bounded
  fixture reduced allocation requests from 17 to 11, without a timing claim.
  A noise-scratch reuse experiment was removed because paired timings showed no
  useful speed gain despite fewer allocations.
  No end-to-end speedup or real-camera image-quality improvement is established.
- Full Windows build, full `Process` integration and user-selected capture testing
  remain outstanding; component checks do not replace them. Shared exposure-error
  correlations and very dark reference-guide observability remain
  modeling limitations; reported uncertainty is not a complete covariance model.

### Current memory and transfer flow

These are code-derived payload sizes, not physical-disk or GPU timing claims.
Let N be sensor pixels and G the recipe's exposure-group count; halos and repeated
passes add traffic beyond nominal full-coverage figures.

- Decoding owns sensor buffers in RAM. Prepared sample, comparison-gain and flag
  tiles occupy 9N bytes on disk, plus headers. Image-noise estimation (when used),
  overview generation and alignment pyramids read those prepared tiles separately.
- Temporal processing uploads 16-byte source taps and, when aligned, 72-byte
  per-output-pixel mappings. Each group returns 72-byte GPU observations to CPU;
  the checked 64-bit CPU Observation representation is 80 bytes. Local detail and
  later consumers still prevent a wholly GPU-resident pipeline.
- Canonical group-cache payload is 36GN bytes. A fresh multi-input run writes it
  once, builds its guide from the resident tile, and reads it for final blending.
  At 24 MP and three groups, removing the former guide reread avoids 2.592 GB of
  group payload plus 216 MB of origin payload. Header/checksum safety remains.
- Native output and measurement sidecars total 20N bytes; the cell guide adds N
  bytes. Prepared analysis also retains motion/reliability and bounded overviews.
  Replacing native output during SR no longer leaves redundant local owners alive
  into depth processing; required native data still remains alive during SR.
- Temporal-combining GPU workspaces remain bounded and operation-scoped.
  CPU/GPU budgets are admission estimates, not a measured universal peak. Local
  alignment checks its host-memory estimate before allocating pair pyramids and
  reliability scratch, including two-capture runs and a disabled fixed reference
  with an enabled alternate. It accounts for retained inspection/store payloads
  and the largest overlapping work stage, not the sum of unrelated phases.
  This host gate does not reserve VRAM or include driver/unified-memory costs;
  GPU allocation checks remain separate. Full Windows/hardware profiling is pending.

### First checks after pulling and building

1. Preserve local edits, pull the latest source without overwriting them, and use
   the Windows build entry point above. Confirm the built worker with
   `build/StackBurst.exe --version` and `--self-check`.
2. Choose a small familiar set, plus a dark/noisy bracket and a highlight-heavy
   bracket. Process explicitly into new outputs. Inspect fine edges, moving
   objects, shadow noise, highlight color and any capture-exclusion diagnostics.
   These are suggested checks, not results already verified on your images.
3. For default display rendering, use a newly imported untouched draft. Check
   its Sigmoid display and editable Local EV/Tone Curve settings and undo.
4. Confirm that a current-format saved result only gains a new reconstruction after
   explicit processing. Retain the actual GPU tile-count and failure diagnostics;
   there is no production CPU fallback to hide an unavailable GPU backend.

The durable scalar, noise and exposure regressions are part of the existing
`--validate-bracketing` suite in the optional diagnostics build described above.
That command runs more than the focused cloud checks and is not available in the
normal shipping executable. Follow the agreed validation scope before running it.

## Optional AI alignment package

Stack's Bracketing reconstruction controls and the standalone Burst window expose **AI-assisted alignment (experimental)**, off by default. The standalone batch manifest accepts `"aiAlignment": true`. The saved recipe keeps the choice; AI requires Automatic local alignment and is not used for panorama. It proposes motion with SEA-RAFT-M, then keeps the shared native RAW refinement, verification and reconstruction rules. Turning it off starts no model process.

Burst's **Alignment model…** control downloads SEA-RAFT-M and its private CUDA PyTorch runtime into `%LOCALAPPDATA%/Stack Burst/Models/SeaRaft`. The Windows x64 product supplies its own isolated Python installer under `Stack/App/Tools/AlignmentInstaller`. The first download is about 2.63 GB. Verification checks the pinned inference sources and checkpoint, then loads the private runtime and checks CUDA access offline. The engine prefers this store. For development it also supports the previous CUDA-v2 sibling deployment prepared by `tools/models/prepare_sea_raft.py`.

Standalone single-photo denoising is available in **Gallery → Denoise photos…**. Burst verifies and installs the selected RGB model in `%LOCALAPPDATA%/Stack Burst/Models/SingleImageDenoise` and exports one linear camera-RGB DNG per input. Burst ships separate ONNX Runtime helpers under `Stack/App/Tools/ModelService` (CPU) and `Stack/App/Tools/GpuModelService` (DirectML), each with its matching DLLs and notices. The GPU picker checks for a hardware adapter in the background. Model weights download on demand.

The standalone command `StackBurst.exe --models list` prints model IDs, tasks, execution providers and download sizes. Use `--models download <id>` or `--models check <id>` for the same installation and local verification operations as the UI. `all` includes SEA-RAFT and its CUDA runtime. `StackBurst.exe --denoise <manifest.json>` consumes the usual `schemaVersion: 1` and `files` list plus a denoiser `model` ID. An optional `outputFolder` names an existing directory. The default creates a Burst output folder beside the inputs.

## Packages

Full Windows builds include the CPU ONNX Runtime helper for single-image RGB denoising under `Stack/App/Tools/ModelService`. In a RAW project, open Interpretation → RGB denoise → Method to select a model. The in-app download verifies the pinned graph, external weights and license before installing them under `%LOCALAPPDATA%/Stack/Models/SingleImageDenoise`. Model selection is stored in the photo recipe.

Stack's desktop Gallery also creates native denoise projects from single RAW or DNG captures. The caption Denoise target and the left rail start the saved model in the background. The compact editor can expand into the normal RAW graph. The packaged CPU and DirectML hosts serve the denoise nodes. For a focused Windows check, run `Stack.exe --validate-gallery-denoise <raw-file> <new-scratch-folder>` with a verified local model installed. For an explicit bracket through the Gallery, `Stack.exe --validate-gallery-burst <folder-with-three-DNGs> <new-scratch-folder>` exercises selection, import and worker completion.

Menu option 3 creates an unsigned installer and portable ZIP for the selected product. It checks the embedded versions of the product's executables and required third-party notices and licenses. Signed public packaging additionally requires code signing, final hashes and the explicit matching-build/source review described in [the source-release checklist](../legal/SOURCE_RELEASE.md). Use the direct release command with `-PublicRelease -ReviewedBuildCommit <full SHA> -CorrespondingSourceReviewed` after that review; the menu does not supply those attestations automatically. Option 5 creates an isolated, unsigned local test installer and portable ZIP using the same application binaries, with a separate installation identity and user profile. FFmpeg is not used or bundled by current Stack builds; packaging rejects a stale app-local FFmpeg provider. Stack's custom draft agreement and acceptance plumbing are archived under `legal/archive/stack-agreement/`; they are not part of current binary packages or a release-approval gate. The source-code license remains at the repository root. Installer creation requires Inno Setup 6. Direct equivalents are `.\tools\release\create_release.ps1 -Product Stack` and `.\tools\release\create_release.ps1 -Product Burst`; omitting `-Product` preserves the full-Stack default. `package_release.ps1` remains a compatible forwarding entry point. Add `-SkipInstaller` for a ZIP-only run or `-SkipBuild` to package already-built binaries whose embedded versions match the requested release. Matching version numbers alone do not prove matching source. Standard/public packaging now requires a clean Git checkout and Python 3.9+, captures the exact source revision before the build and checks it again afterward. Commit intended version/input changes before packaging. `-LocalTestPackage` preserves dirty-worktree development packaging and is not distributable.

Current packages go to `outputs/releases/current/Stack/` and `outputs/releases/current/Burst/`. A run archives only that product's preceding output under `outputs/releases/archive/<product>/`; local test outputs and their archives are similarly isolated. A custom `-OutputDir` is the parent of these product subfolders. Full installers are named `StackSetup-<tag>-win-x64.exe`; Burst installers are named `StackBurstSetup-<tag>-win-x64.exe`. Each product has its own ZIP, SBOM, and `<artifact-name>-SHA256SUMS.txt`. Standard/public outputs also contain `<artifact-name>-source/` with the tracked-source ZIP, provenance, dependency evidence and a separate checksum list, plus a `<artifact-name>-<tag>-source-bundle.zip` included in the main release checksums. Distribute that source-bundle ZIP with the matching binaries, plus any additional corresponding source required by review.

Both products retain dependency license texts, the Adobe DNG notice and a matching LibRaw source ZIP. Installers show no Stack agreement or disclosure page, and silent installation does not require `/ACCEPTEULA`. Full Stack starts without an agreement gate; Settings > Legal opens the retained third-party documents. On upgrade the installer removes only the four obsolete agreement documents from `Stack/App/Legal`; existing user preferences and historical acceptance records are not used or rewritten. A normal incremental build likewise removes only those obsolete documents from the developer payload, and package validation rejects them if stale files are found.

[products.json](../tools/release/products.json) declares the common burst payload, build targets, signing ownership, shell CLSIDs, and each product's required files. Full Stack includes `Stack.exe`, `StackBurst.exe`, and its application resources. Burst only includes `StackBurst.exe`, the shell adapter, its runtime and notices, and a capability README. The installers have separate identities and folders, and reject an overlapping product folder. If both products are installed, each owns a private copy of the same engine binary so updates and uninstall do not remove another installation's files. The application always uses its own bundled worker. Neither installer implicitly owns the other product's writable data. `finalize_runtime_layout.ps1` remains a developer migration cleanup tool for a full deployment containing existing user state; package validation uses the product manifest and does not require developer settings or caches.

Both installers automatically register the native x64 Explorer command; there is no optional integration checkbox. On Windows 11 it appears under **Show more options**; modern top-level integration needs a signed app-identity package and is not supplied. ARM64 installations can use the x64 standalone window through supported emulation, but do not register this x64 in-process DLL in native ARM64 Explorer. ZIP extraction does not register shell integration. [BurstShellRegistration.iss](../installer/BurstShellRegistration.iss) owns one shared visible verb and distinct installation CLSIDs. It prefers standalone Burst, then full Stack, then their local-test variants; install/uninstall recomputes the provider without sharing uninstall-owned files. A common installation mutex prevents concurrent family installers from racing the registration. Locked shell DLL replacement/removal may require a restart.

The adapter only transports the complete selected path array to its own sibling engine. The UTF-8 selection contract is `{"schemaVersion":1,"files":["absolute path", "..."]}`, limited to 100,000 files and 16 MiB, in `%TEMP%/StackBurst/Selections/<GUID>/selection.json`. The GUI reads and validates it, then removes only this owned manifest and empty directory. Menu construction does no file enumeration or processing; decoding, grouping and output stay outside Explorer. The standalone window supplies editable DNG and finished TIFF/JPEG/PNG output beside originals or in a new subfolder. The folder Gallery restores its last folder and Grid or Filmstrip layout. Explorer opens as a large folder window and uses Stack's navigation. Choosing a folder loads its direct RAW contents into Gallery, with optional subfolders and background metadata enrichment. Grid and Filmstrip use Stack's sorting and support manual groups. Dropping photos onto Merge submits those captures as a single job. The selection context menu offers automatic discovery separately.

An ordinary launch opens Gallery with zero project tabs. Previously saved merges remain available through the Stack menu and their outputs through All exports. Middle-click a project card to close it or right-click for Stack's project menu. Gallery opens with Stack’s navigator beside the sidebar, its Grid and Filmstrip switch at the bottom, and an optional image-properties inspector on the right. Original images shows the captures in the folder. Brackets lists multi-source projects, Denoise lists single-source projects and denoised outputs, and the chain beside their counts selects both. Browse opens the floating Explorer from its current icon position. Its folder view offers Name, Date created and Date modified sorting plus List and Grid in the ellipsis menu. In Filmstrip the thumbnails span the area beneath the preview and inspector. More opens the Merge settings tab for future Gallery drops. Saved projects provide Edit, Merge settings and Look tools in this panel.

The standalone queue admits up to two concurrent jobs. It checks available RAM and system commit against active reservations, then available CPU time and the processing adapter's graphics-memory budget. Jobs waiting for capacity remain in the queue and expose their status. OpenGL work runs on the process GPU thread. Stack continues to call the headless worker.

New Stack burst merges and the standalone window start at native Bayer resolution
with **Search for extra detail** off. Batch manifests opt into that search with
`autoResolution: true` (default false). New jobs default to `smoothing: "adaptive"`
and accept `"off"`, `"all"` or `"sr-only"`. Older manifests with explicit
`directionalDenoise` select all or off. A `reviewOnly` batch returns aligned
region evidence without writing a master. Both interfaces author the same review
instructions and rendering mask.
For highlights clipped in every exposure, new recipes default to
`clippedHighlights: "smooth-white"`. Enabling **Estimate clipped highlight color**
selects `"estimate-color"`. Earlier bracket recipes retain color estimation when reopened.
An editable DNG stores the Bayer result or three-channel floating-point
LinearRaw when the engine reconstructs camera RGB.

## First-run settings and reinstall comparisons

Portable and installed Full Stack use the same executable and first-run profile. `src/App/settings/AppearanceTheme.cpp` owns `MakeFirstRunAppearanceLibrary`; `src/Raw/RawViewportSettings.h` and `RawViewportPreferences` own image-preview defaults. Package staging excludes developer user data. Put shared product defaults in those owners, rather than copying a developer settings file into an installer or maintaining a second installer-only profile.

Portable preferences live at `Stack/User/Settings` beside the executable. Installed preferences live at `%APPDATA%/Stack/User/Settings`; caches use `%LOCALAPPDATA%/Stack`. An upgrade or reinstall normally preserves these preferences, so an existing selection can differ from a changed first-run default. Back up and change only the relevant preference files when the user requests a reset/comparison; do not remove their library, project, palette or background data to test defaults.

Within an agreed validation scope, `Stack.exe --validate-appearance-settings` checks the shared profile and appearance persistence/migrations. `Stack.exe --validate-settings-defaults <new-output-folder>` exercises actual appearance and viewport settings file I/O through both runtime layouts beneath that isolated folder. Run it again with `--reload` in a new process to verify the saved files. It does not modify the user's settings, install the program, or establish rendered appearance. `StackAppPathsTests` covers portable/installed directory and migration contracts.

## Source assets

The [repository layout](REPOSITORY.md) lists the source, tool and local-output folders. Generated splash, icon and composite-font headers are ignored; their source assets and bake scripts belong in Git. The program icon source is `Assets/Icons/Stack.png`. The whole `website/` folder is local and is not required to build the app.

CMake runs the asset bake scripts as part of the app build. Raster UI icons are read from `Assets/Icons/` by [bake_tab_icons.py](../tools/assets/bake_tab_icons.py) and embedded in generated C++ headers; the packaging script does not copy that source folder. The icon baker needs Python with Pillow installed. When moving source assets, update their bake-script paths before building. The navigation rail's vector glyphs are drawn by [NavigationGlyphs.cpp](../src/App/NavigationGlyphs.cpp) and compile directly into the app without a raster bake.
