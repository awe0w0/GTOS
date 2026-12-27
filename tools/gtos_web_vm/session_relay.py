"""Use only additions from the Windows viewer of this one packaged VM."""
from pathlib import Path
import sys

tools = Path(__file__).resolve().parent
sys.path.insert(0, str(tools))
from extra_sites import session_domains
from gtos_content_https_proxy import main

if __name__ == '__main__':
    directory = Path(sys.argv.pop(1))
    if directory.parent != tools.parent / 'sessions' or directory.is_symlink():
        raise ValueError('Expected a local session directory')
    main(session_domains=lambda requested: session_domains(directory, requested))
