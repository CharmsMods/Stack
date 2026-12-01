"""Install or check Burst's optional CUDA alignment package in the user's model store."""
import argparse
import contextlib
import ctypes
import hashlib
import json
import msvcrt
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
import uuid
import zipfile

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
from package_sources import installed_bytes

PROFILE = 'sea-raft-m-cb8cfbf14c5e-4iters-fp32-rgb-area-p95-cuda-v2'
MODEL = json.loads((TOOLS / 'artifacts.json').read_text())['files']
WHEELS = json.loads((TOOLS / 'runtime-assets.json').read_text())['wheels']
RUNTIME = hashlib.sha256(''.join(wheel['sha256'] for wheel in WHEELS).encode('ascii')).hexdigest()
TOTAL = sum(asset['bytes'] for asset in MODEL + WHEELS)


def digest(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def publish_json(path, value):
    temporary = path.with_suffix('.new')
    temporary.write_text(json.dumps(value), encoding='utf-8')
    # A Windows progress reader may briefly hold the previous file open.
    for attempt in range(10):
        try:
            os.replace(temporary, path)
            return
        except PermissionError:
            if attempt == 9:
                raise
            time.sleep(0.02)


class Progress:
    def __init__(self, directory):
        self.directory = directory
        self.bytes = 0
        self.last = 0

    def check(self):
        if (self.directory / 'cancel').exists():
            raise InterruptedError('Download canceled.')

    def update(self, state, detail, force=False):
        self.check()
        if not force and time.monotonic() - self.last < 0.35:
            return
        self.last = time.monotonic()
        publish_json(self.directory / 'status.json',
                     dict(state=state, downloaded=self.bytes, total=TOTAL, detail=detail))


def download(asset, target, progress):
    if not asset['url'].startswith('https://'):
        raise ValueError('Unsupported model asset address')
    label = asset.get('name', asset.get('target'))
    if shutil.disk_usage(target.parent).free < asset['bytes'] + 128 * 1024**2:
        raise OSError('There is insufficient free space to download ' + label + '.')
    progress.update('downloading', 'Downloading ' + label, True)
    start = progress.bytes
    for attempt in range(3):
        offset = target.stat().st_size if target.exists() else 0
        headers = {'User-Agent': 'Stack-Burst-Model-Installer'}
        if offset:
            headers['Range'] = f'bytes={offset}-'
        try:
            with urllib.request.urlopen(urllib.request.Request(asset['url'], headers=headers), timeout=30) as response:
                if offset and (response.status != 206 or not response.headers.get('Content-Range','').startswith(f'bytes {offset}-')):
                    offset = 0
                    if response.status != 200:
                        raise OSError('Invalid partial download response')
                with target.open('ab' if offset else 'wb') as dest:
                    while chunk := response.read(1024 * 1024):
                        progress.check()
                        offset += len(chunk)
                        if offset > asset['bytes']:
                            raise ValueError(label + ' exceeds its published size')
                        dest.write(chunk)
                        progress.bytes = start + offset
                        progress.update('downloading', 'Downloading ' + label)
            if offset != asset['bytes']:
                raise OSError('Incomplete download of ' + label)
            break
        except InterruptedError:
            raise
        except OSError:
            if attempt == 2:
                raise
            progress.check()
    progress.update('verifying', 'Checking ' + label, True)
    if digest(target) != asset['sha256']:
        raise ValueError('Checksum mismatch for ' + label)


def unpack(wheel, packages, progress):
    with zipfile.ZipFile(wheel) as archive:
        members = archive.infolist()
        required = sum(member.file_size for member in members)
        if required > 12 * 1024**3 or required + 128 * 1024**2 > shutil.disk_usage(packages).free:
            raise OSError('There is insufficient free space to unpack the CUDA runtime.')
        for member in members:
            progress.check()
            target = (packages / member.filename).resolve()
            if not target.is_relative_to(packages) or ':' in member.filename:
                raise ValueError('Unexpected path in the published wheel.')
            if member.is_dir():
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(member) as source, target.open('wb') as dest:
                while chunk := source.read(1024 * 1024):
                    progress.check()
                    dest.write(chunk)


def checked_model(root):
    for asset in MODEL:
        target = root / asset['target']
        if not target.is_file() or digest(target) != asset.get('installedSha256', asset['sha256']):
            raise ValueError('Missing or damaged ' + asset['target'] + '. Download again to repair it.')
    if not (root / 'worker.py').is_file() or digest(root / 'worker.py') != digest(TOOLS / 'worker.py'):
        raise ValueError('The installed alignment adapter needs to be refreshed.')


def check_runtime(root):
    if (root / 'packages' / 'stack-runtime.sha256').read_text().strip() != RUNTIME:
        raise ValueError('The installed CUDA runtime needs to be refreshed.')
    probe = ("import sys,pathlib; r=pathlib.Path(sys.argv[1]); "
             "sys.path[:0]=[str(r/'packages'),str(r/'core')]; "
             "import torch,numpy,safetensors; from raft import RAFT; "
             "assert torch.__version__=='2.6.0+cu124', 'Unexpected CUDA runtime'; "
             "assert torch.cuda.is_available(), 'SEA-RAFT requires an NVIDIA CUDA GPU and compatible driver'; "
             "print(torch.cuda.get_device_name(0))")
    result = subprocess.run([sys.executable, '-I', '-B', '-c', probe, str(root)], capture_output=True,
                            text=True, timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        details = result.stderr.strip().splitlines()
        raise ValueError(details[-1] if details else 'The CUDA runtime could not start.')
    return result.stdout.strip()


@contextlib.contextmanager
def installation_lock(root):
    with (root / 'install.lock').open('a+b') as lock:
        lock.seek(0)
        try:
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        except OSError as error:
            raise RuntimeError('Another Burst session is installing this model. Check again after it finishes.') from error
        try:
            yield
        finally:
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)


def install(root, progress):
    try:
        driver = ctypes.WinDLL('nvcuda.dll', winmode=0x800)  # LOAD_LIBRARY_SEARCH_SYSTEM32
        count = ctypes.c_int()
        if driver.cuInit(0) or driver.cuDeviceGetCount(ctypes.byref(count)) or count.value < 1:
            raise OSError('No CUDA device')
    except OSError as error:
        raise RuntimeError('SEA-RAFT requires an NVIDIA CUDA GPU and compatible Windows driver.') from error
    root.mkdir(parents=True, exist_ok=True)
    with installation_lock(root):
        return install_locked(root, progress)


def install_locked(root, progress):
    # A fresh install publishes runtime.json last. Repair retains verified
    # payloads, including the large runtime when only the checkpoint is missing.
    runtime_marker = root / 'packages' / 'stack-runtime.sha256'
    reuse = runtime_marker.is_file() and runtime_marker.read_text().strip() == RUNTIME
    # A forced Windows shutdown can interrupt cleanup while writing a wheel.
    # Only collect scratch folders created by this installer, under the lock.
    for stale in root.glob('.download-*'):
        if (stale.is_dir() and not stale.is_symlink() and not stale.is_junction()
                and (stale / '.burst-install').is_file()):
            shutil.rmtree(stale)
    with tempfile.TemporaryDirectory(prefix='.download-', dir=root) as td:
        scratch = Path(td)
        (scratch / '.burst-install').touch()
        for asset in MODEL:
            target = root / asset['target']
            if target.is_file() and digest(target) == asset.get('installedSha256', asset['sha256']):
                progress.bytes += asset['bytes']
                continue
            raw = scratch / 'asset.part'
            download(asset, raw, progress)
            if 'installedSha256' in asset:
                raw.write_bytes(installed_bytes(asset['target'], raw.read_bytes()))
                if digest(raw) != asset['installedSha256']:
                    raise ValueError('Could not prepare the pinned alignment sources.')
            target.parent.mkdir(parents=True, exist_ok=True)
            os.replace(raw, target)
        worker_tmp = scratch / 'worker.py'
        shutil.copyfile(TOOLS / 'worker.py', worker_tmp)
        os.replace(worker_tmp, root / 'worker.py')
        checked_model(root)
        if reuse:
            try:
                device = check_runtime(root)
            except (OSError, ValueError):
                reuse = False
        if not reuse:
            packages = scratch / 'packages'
            packages.mkdir()
            for wheel in WHEELS:
                archive = scratch / 'wheel.part'
                download(wheel, archive, progress)
                progress.update('verifying', 'Installing ' + wheel['name'], True)
                unpack(archive, packages, progress)
                archive.unlink()
            (packages / 'stack-runtime.sha256').write_text(RUNTIME)
            # Keep the previous runtime recoverable if a live worker prevents publication.
            destination = root / 'packages'
            previous = root / ('.previous-' + uuid.uuid4().hex)
            if destination.exists():
                os.replace(destination, previous)
            try:
                os.replace(packages, destination)
                device = check_runtime(root)
            except BaseException:
                if previous.exists():
                    if destination.exists():
                        os.replace(destination, packages)
                    os.replace(previous, destination)
                raise
            if previous.exists():
                shutil.rmtree(previous, ignore_errors=True)
        progress.check()
        for source, target in [('artifacts.json', 'source.json'), ('NOTICE.md', 'NOTICE.md')]:
            shutil.copyfile(TOOLS / source, scratch / target)
            os.replace(scratch / target, root / target)
        publish_json(root / 'runtime.json', dict(version=1, profile=PROFILE, python='@burst-embedded',
                                                runtimeSha256=RUNTIME))
        return device


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('operation', choices=['check', 'download'])
    parser.add_argument('root', type=Path)
    parser.add_argument('status_dir', type=Path)
    args = parser.parse_args()
    progress = Progress(args.status_dir)
    try:
        if args.operation == 'check':
            marker = args.root / 'runtime.json'
            if not marker.is_file():
                progress.update('missing', 'Ready to download.', True)
                return 0
            manifest = json.loads(marker.read_text())
            if (manifest.get('profile') != PROFILE or manifest.get('python') != '@burst-embedded'
                    or manifest.get('runtimeSha256') != RUNTIME):
                raise ValueError('The installed alignment package needs to be refreshed.')
            checked_model(args.root)
            device = check_runtime(args.root)
        else:
            device = install(args.root, progress)
        progress.bytes = TOTAL
        progress.update('installed', 'Verified locally on ' + device, True)
        return 0
    except InterruptedError:
        publish_json(args.status_dir / 'status.json', dict(state='canceled', detail='Canceled.'))
    except Exception as error:
        publish_json(args.status_dir / 'status.json', dict(state='failed', detail=str(error)[:1000]))
    return 1


if __name__ == '__main__':
    sys.exit(main())
