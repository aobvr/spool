"""Put Spool's one-page site together, ready to serve.

    python tools/build-site.py <out folder> [--repo owner/name]

Copies site/ (index.html with {{REPO}} and {{VERSION}} filled in, the style, the script, the favicon and site/media if
there is one), the pictures it shows from docs/img into img/, and the window's fonts with their licences from
plugins/deck/fonts into fonts/. {{VERSION}} is the project version in CMakeLists.txt; --repo defaults to the origin
remote's owner/name. The GitHub Pages workflow (.github/workflows/pages.yml) runs this. Standard library only.
"""
import argparse
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
PICTURES = ['deck-demo.mp4', 'deck-demo-poster.png', 'deck-hero.png', 'deck-live.png', 'deck-print.png',
            'deck-settings.png', 'feature-speed.png', 'feature-step.png', 'feature-print.png', 'signal-path.svg',
            'social-preview.png']


def version():
    text = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
    found = re.search(r'project\(\s*Spool\s+VERSION\s+([0-9.]+)', text)
    if not found:
        sys.exit('no project(Spool VERSION ...) in CMakeLists.txt')
    return found.group(1)


def origin_repo():
    try:
        url = subprocess.run(['git', '-C', str(ROOT), 'remote', 'get-url', 'origin'], capture_output=True, text=True,
                             check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None
    found = re.search(r'github\.com[:/]([^/]+/[^/]+?)(?:\.git)?$', url)
    return found.group(1) if found else None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('out')
    parser.add_argument('--repo')
    args = parser.parse_args()
    repo = args.repo or origin_repo()
    if not repo:
        sys.exit('no --repo given and no GitHub origin remote to take it from')
    out = pathlib.Path(args.out)
    if out.exists():
        shutil.rmtree(out)
    (out / 'img').mkdir(parents=True)
    (out / 'fonts').mkdir()

    site = ROOT / 'site'
    page = (site / 'index.html').read_text(encoding='utf-8')
    page = page.replace('{{REPO}}', repo).replace('{{VERSION}}', version())
    if '{{' in page:
        sys.exit('index.html has a placeholder left: ' + page[page.index('{{'):page.index('{{') + 20])
    (out / 'index.html').write_text(page, encoding='utf-8')
    for name in ('site.css', 'site.js', 'favicon.svg'):
        shutil.copyfile(site / name, out / name)
    if (site / 'media').is_dir():
        shutil.copytree(site / 'media', out / 'media')
    for name in PICTURES:
        shutil.copyfile(ROOT / 'docs' / 'img' / name, out / 'img' / name)
    for font in (ROOT / 'plugins' / 'deck' / 'fonts').iterdir():
        if font.suffix in ('.ttf', '.txt'):
            shutil.copyfile(font, out / 'fonts' / font.name)
    print(f'site for {repo} {version()} in {out}')


if __name__ == '__main__':
    main()
