"""Content transformations for the published, pinned SEA-RAFT inference sources."""
import re


def installed_bytes(target, contents):
    if target not in ('core/raft.py', 'core/utils/utils.py'):
        return contents
    text = contents.decode('utf-8').replace('\r\n', '\n')
    if target == 'core/raft.py':
        if text.count('init_weight=True') != 2:
            raise ValueError('Unexpected SEA-RAFT weight initialization')
        text = text.replace('init_weight=True', 'init_weight=False')
        text = text.replace('from huggingface_hub import PyTorchModelHubMixin', '')
        text, count = re.subn(r'class RAFT\(.*?\n\):', 'class RAFT(nn.Module):',
                              text, count=1, flags=re.S)
        if count != 1:
            raise ValueError('Unexpected SEA-RAFT class declaration')
    else:
        if text.count('from scipy import interpolate') != 1:
            raise ValueError('Unexpected SEA-RAFT training imports')
        text = text.replace('from scipy import interpolate\n', '').replace(
            'def forward_interpolate(flow):\n',
            'def forward_interpolate(flow):\n    from scipy import interpolate\n')
    return text.encode('utf-8')
