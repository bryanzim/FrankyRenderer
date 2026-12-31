"""Restore hash-verified MinGW runtime packages, build tagged source libraries,
and compile the pinned libplacebo fork.

Python 3.15+ supplies tar.zst support. No global MSYS2 installation is needed.
The compiler runtime DLLs stay on the MSYS2 packages; the remaining renderer
libraries are built from deps/runtime-sources.lock.json.
"""
import hashlib,json,pathlib,tarfile,urllib.request
ROOT=pathlib.Path(__file__).resolve().parents[1]
def main():
    for item in json.loads((ROOT/'deps/packages.lock.json').read_text()):
        url=item['url']
        if not url.startswith('https://mirror.msys2.org/mingw/ucrt64/'):
            raise ValueError('Unexpected package origin')
        cache=ROOT/'deps/packages'/url.rsplit('/',1)[1]
        cache.parent.mkdir(parents=True,exist_ok=True)
        if not cache.exists():
            with urllib.request.urlopen(url,timeout=120) as r:cache.write_bytes(r.read())
        if hashlib.sha256(cache.read_bytes()).hexdigest()!=item['sha256']:
            raise ValueError('SHA256 mismatch: '+cache.name)
        destination=ROOT/'deps/msys';destination.mkdir(parents=True,exist_ok=True)
        with tarfile.open(cache,'r:zst') as archive:archive.extractall(destination,filter='data')
        print('Verified',item['package'],flush=True)
    from build_runtime import build as build_runtime
    build_runtime('x64')
    from build_libplacebo import main as build_libplacebo
    build_libplacebo()
if __name__=='__main__':main()
