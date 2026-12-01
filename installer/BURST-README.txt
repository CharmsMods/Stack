Stack Burst

This package installs the same StackBurst.exe processing component used by the
full Stack application, together with its required RAW runtime and notices.

In Stack Burst, choose Open folder or drop a folder into Gallery to browse its
original RAWs in Grid or Filmstrip. Gallery includes subfolders by default.
Use the folder selector to narrow the view. In View options, change the sort
order or turn off Include subfolders to see only captures directly inside the
current folder. Search or Ctrl+F searches RAW filenames and subfolder names
below the current location. Opening a single RAW selects it in its folder's
Filmstrip. Burst remembers the chosen sort mode and custom order for each folder.
Use Denoise photos to choose Restormer Real Photo or DRUNet Gaussian Noise on
a compatible DirectML GPU, or SCUNet Real Photo or NIND Photo U-Net on CPU.
Download the model once, choose Verify files to check it offline, then denoise the selected
RAWs. Each source gets its own job and produces an editable linear RGB DNG.
Burst stores these models under %LOCALAPPDATA%\Stack Burst\Models\SingleImageDenoise.
For multi-frame AI-assisted alignment, use Alignment model to download SEA-RAFT-M
and its private CUDA runtime (about 2.63 GB, Windows x64 with an NVIDIA CUDA GPU).
Choose Find bursts in folder, or select captures and choose Find bursts in
selection, to review compatible groups. Dropping several files opens that
selection directly for review.
You can also select captures in File Explorer, right-click, and choose
"Burst denoise with Stack". On Windows
11 the command is under "Show more options". Both installers automatically enable integration
on native x64 Windows. Portable ZIPs do not register it.

Each compatible set gets a project thumbnail in the sidebar. Select one to
browse its captures and results in Grid or Filmstrip. Choose Merge settings to
pick the output formats and destination, then Merge burst, or Merge all ready
to submit all ready projects with those settings. DNG is selected by default.
You can add captures or switch projects while jobs are running. Up to two jobs
can run together. Jobs that need more memory wait or retry at full quality.
Cancel burst applies to the selected project. Closing the window sends it to the Windows system tray.
Your batch keeps running, and you can reopen the window or exit from the tray.
Choose All exports in the sidebar to browse the files saved during the session.
Open all DNGs with lets you choose a Windows application for the exported DNGs.
Burst reads the selected files from their original paths and works locally.
Original camera files remain read-only.

Auto resolution checks detail in independent captures and chooses a native
Bayer merge, native-size camera RGB or a larger reconstruction up to 4x per
dimension. New bursts adapt smoothing to measured noise and frame agreement.
Highlights clipped in every exposure fade toward white by default. Enable
"Estimate clipped highlight color" to infer their color from neighboring measurements.
Review uncertain areas to compare aligned inputs, protect detail, reduce
speckles, ignore one capture locally or darken a shadow. The shadow mask
is editable in Stack. Enable future suggestions to remember a confirmed example.
Output formats are editable DNG, 16-bit TIFF, JPEG, and PNG. DNG stores
the processed Bayer mosaic or reconstructed linear camera RGB. TIFF, JPEG, and PNG
use the same default tone, gamut and display transform as Stack. Authored edits
in a Stack project can intentionally change that finish. Supported input extensions are .arw, .srf, .sr2, .raw, and
.dng; the engine checks each capture's supported sensor layout and metadata.
Unsupported captures and sets that cannot form a compatible burst are reported.

Command-line entry points from this installation folder:
  .\StackBurst.exe --files <RAW> <RAW> [RAW ...]
  .\StackBurst.exe --analyze <manifest.json>
  .\StackBurst.exe --batch <manifest.json>

The UTF-8 manifest uses schemaVersion 1 and an array named files containing
absolute input paths. Batch jobs also accept outputFormats (an array of dng,
tiff, jpeg, and/or png) and destination (beside or folder). Optional fields
include autoResolution (boolean, default false), smoothing (adaptive, off,
sr-only or all), and clippedHighlights (smooth-white or estimate-color).
The older directionalDenoise boolean
still selects all or off. Set reviewOnly to true to inspect a set before
export. The review event includes grid dimensions, feature signatures and a
suggested cell. The reviews object accepts saved recipe reviewMarks arrays
keyed by the selection set identity. Example:
  {"schemaVersion":1,"files":["C:\\Photos\\01.ARW","C:\\Photos\\02.ARW"],
   "outputFormats":["dng","tiff","jpeg","png"],"destination":"folder"}

Diagnostic commands:
  .\StackBurst.exe --version
  .\StackBurst.exe --self-check
  .\StackBurst.exe --process <new-output-directory> <RAW> <RAW> [RAW ...]

The --process diagnostic command treats the supplied RAW files as one explicit
denoise group and writes an internal result.bracket artifact in a new output
directory. Use the normal window or --batch for grouping and finished outputs.
For scripted checks, explicitly wait for this GUI executable and collect its
exit code/output; launching it from a console alone may return immediately.

The --worker interface is an internal, versioned interface used by Stack. Its
handle arguments are supplied by the calling application; do not fabricate them.

Full Stack and Stack Burst use separate installation folders and uninstall
identities. If both are installed, each owns a private copy of the same engine
binary, so removing one product does not break the other. Full Stack uses only
the engine in its own installation; it does not discover another installation.
The Explorer command appears once when both products are installed. It prefers
standalone Stack Burst, then full Stack, then isolated local-test installations.
Uninstalling the active provider redirects the command to a remaining provider.

The current Explorer adapter is native x64. On ARM64 Windows the x64 application
may run through supported emulation, but this package does not register an
ARM64 Explorer extension. Use the standalone window instead. Modern Windows 11
top-level menu integration requires a signed identity package and is not included.
An Explorer-loaded adapter may require a Windows restart after upgrade/uninstall;
the installer reports when replacement or removal has been scheduled.

This product includes DNG technology under license by Adobe.
See Stack/App/Legal/Adobe-DNG-Notice.txt for the source of this notice.
