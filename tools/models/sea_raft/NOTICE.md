# Optional SEA-RAFT alignment package

Inference requires an available CUDA GPU and a CUDA-enabled PyTorch runtime.
Unavailable CUDA or a failed CUDA operation is an explicit job failure; the
adapter never substitutes CPU inference. Checkpoint loading on the CPU and
copying completed motion fields back to host memory are intentional staging.

SEA-RAFT was developed by its upstream authors, not by Stack. Code is from
princeton-vl/SEA-RAFT, commit 9137517ba24e628442aec097d3afe71d03503b75.
Retain `LICENSE-SEA-RAFT.txt` with this package. The checkpoint is
MemorySlices/Tartan-C-T-TSKH-spring540x960-M, revision
eb97ef34ba5d856c3fa2cdcd073150c057ac8b69; retain its `MODEL-CARD.md` and the
upstream license. Artifact URLs and checksums are in `artifacts.json` in the
source tooling.

Stack's adapter removes the online model-loading mixin, disables initialization
that is overwritten by the complete checkpoint, and defers an unused training
helper's scipy import. It keeps the network and strict checkpoint loading.
The model proposes motion; Stack verifies it against RAW captures and never
uses generated image pixels.

Burst ships the Python Software Foundation's embeddable Windows interpreter
and its license with the alignment installer. Downloading SEA-RAFT installs
the pinned CUDA PyTorch, NumPy and safetensors wheels and their dependencies
in the per-user model folder. Their licenses and distribution metadata are
retained inside `packages`. The development preparation tool can also refer to
an explicitly selected local interpreter.
