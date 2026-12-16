"""Make the README's moving picture and the site's clip from the Deck's demo frames.

    python tools/demo-media.py <frames folder> [<out folder>]

The frames come from the hidden test "[.demo]" in plugins/deck/tests/tab_layout_test.cpp: frame-NNNN.png, 25 a
second, at twice the window's size (1440 x 860). Build spool_deck_tests in a release tree (so the window carries no
development identity) and run it with the argument "[.demo]"; the frames land in <build>/snapshots/demo.

Writes into <out folder> (docs/img by default):
    deck-demo.gif         960 px wide, 20 frames a second, looping: the README's picture
    deck-demo.mp4         1440 px, H.264: the site's clip
    deck-demo-poster.png  the frame at RESULT 150, for the clip's poster
Needs ffmpeg on PATH. Standard library only.
"""
import pathlib
import shutil
import subprocess
import sys

POSTER_FRAME = 84  # THRU 1.2 s + TAPE 0.6 s + the 1.2 s glide: RESULT 150 reached


def run(args):
    print(' '.join(str(a) for a in args))
    subprocess.run([str(a) for a in args], check=True)


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    frames = pathlib.Path(sys.argv[1])
    out = pathlib.Path(sys.argv[2]) if len(sys.argv) == 3 else pathlib.Path(__file__).resolve().parent.parent / 'docs' / 'img'
    if not (frames / 'frame-0000.png').is_file():
        sys.exit(f'no frame-0000.png in {frames}')
    if shutil.which('ffmpeg') is None:
        sys.exit('ffmpeg is not on PATH')
    out.mkdir(parents=True, exist_ok=True)
    pattern = frames / 'frame-%04d.png'
    ffmpeg = ['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-framerate', '25', '-i', pattern]

    gif_filter = ('fps=20,scale=960:-1:flags=lanczos,split[a][b];'
                  '[a]palettegen=max_colors=96:stats_mode=diff[p];'
                  '[b][p]paletteuse=dither=bayer:bayer_scale=5:diff_mode=rectangle')
    run(ffmpeg + ['-vf', gif_filter, '-loop', '0', out / 'deck-demo.gif'])
    run(ffmpeg + ['-c:v', 'libx264', '-preset', 'slow', '-crf', '18', '-pix_fmt', 'yuv420p', '-movflags', '+faststart',
                  out / 'deck-demo.mp4'])
    shutil.copyfile(frames / f'frame-{POSTER_FRAME:04d}.png', out / 'deck-demo-poster.png')
    for name in ('deck-demo.gif', 'deck-demo.mp4', 'deck-demo-poster.png'):
        print(f'{name}: {(out / name).stat().st_size / 1e6:.2f} MB')


if __name__ == '__main__':
    main()
