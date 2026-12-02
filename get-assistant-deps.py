#!/usr/bin/env python3
"""MIT. Install the version-pinned assistant components and resources (Python 3.12+)."""
import argparse,hashlib,pathlib,re,shutil,tarfile,tempfile,urllib.request
VERSION='1.4.0-demo4'
ARCHIVE_SHA256='1710aeb538ccfadb2868c9896561dcd51a68b228387117aafab8d8c59b131719'
REPOSITORY='LingCoreX-AI/LingASR'
NAME=f'lingasr-assistant-{VERSION}-deps'

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive',type=pathlib.Path,help='offline SDK tar.gz; requires matching .sha256 file')
    parser.add_argument('--destination',type=pathlib.Path,default=pathlib.Path(__file__).resolve().parents[1]/'assistant-deps')
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='lingasr-sdk-') as temp:
        temp=pathlib.Path(temp)
        if args.archive:
            archive=args.archive.resolve();checksum=pathlib.Path(str(archive)+'.sha256').read_text()
        else:
            url=f'https://github.com/{REPOSITORY}/releases/download/assistant-v{VERSION}/{NAME}.tar.gz'
            archive=temp/(NAME+'.tar.gz')
            print(f'Downloading {REPOSITORY} assistant {VERSION} dependencies')
            with urllib.request.urlopen(url+'.sha256',timeout=30) as response:checksum=response.read(4096).decode()
            with urllib.request.urlopen(url,timeout=120) as response,archive.open('wb') as output:shutil.copyfileobj(response,output)
        parts=checksum.strip().split()
        if len(parts)!=2 or not re.fullmatch('[0-9a-f]{64}',parts[0]) or parts[1]!=NAME+'.tar.gz':
            raise ValueError('Invalid release checksum record')
        if parts[0]!=ARCHIVE_SHA256 or hashlib.sha256(archive.read_bytes()).hexdigest()!=ARCHIVE_SHA256:raise ValueError('SDK archive checksum mismatch')
        unpack=temp/'unpacked';unpack.mkdir()
        with tarfile.open(archive) as tar:
            for item in tar.getmembers():
                target=(unpack/item.name).resolve()
                if not target.is_relative_to(unpack) or item.issym() or item.islnk() or not (item.isfile() or item.isdir()):
                    raise ValueError('Unsafe SDK archive member')
            tar.extractall(unpack,filter='data')
        sdk=unpack/NAME
        for line in (sdk/'SHA256SUMS').read_text().splitlines():
            digest,name=line.split('  ',1);path=(sdk/name).resolve()
            if not path.is_relative_to(sdk) or hashlib.sha256(path.read_bytes()).hexdigest()!=digest:
                raise ValueError('SDK file checksum mismatch')
        destination=args.destination.resolve();destination.mkdir(parents=True,exist_ok=True)
        for folder in ['components','assets','licenses']:
            shutil.copytree(sdk/folder,destination/folder,dirs_exist_ok=True)
        for name in ['manifest.json','SHA256SUMS','LICENSE.md','NOTICE']:
            shutil.copyfile(sdk/name,destination/name)
        print(f'Installed LingASR assistant {VERSION} dependencies in {destination}')
if __name__=='__main__':main()
