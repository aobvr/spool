# Fonts for the Deck's editor

The Deck's window follows `docs\design\deck-style.md` (after aobvr.com): Instrument Sans Bold for display, Inter for everything else. These files are embedded in the plugin as binary data (PLAN T3.07). Both families are under the SIL Open Font License 1.1, which allows bundling them with software as long as the licence travels with them and the fonts are not sold on their own; each licence is beside its fonts.

| File | Family, weight | Version | Source | SHA-256 |
|---|---|---|---|---|
| `Inter-Regular.ttf` | Inter, 400 | 4.001 | Inter 4.1 release, `Inter-4.1.zip` (33,707,794 bytes), `extras/ttf/`, https://github.com/rsms/inter/releases/tag/v4.1 | `40d692fce188e4471e2b3cba937be967878f631ad3ebbbdcd587687c7ebe0c82` |
| `Inter-Medium.ttf` | Inter, 500 | 4.001 | the same | `97ad806f526e41546d46365bb3a393145f75b7b1568913db74549ad8b8dba872` |
| `Inter-SemiBold.ttf` | Inter, 600 | 4.001 | the same | `78a843fade9d4612a5567302fb595b56976eb5fcebf4fea5a5912d638bafcde3` |
| `Inter-OFL.txt` | Inter's licence | | `LICENSE.txt` of the same zip | |
| `InstrumentSans-Bold.ttf` | Instrument Sans, 700 | 1.000 | https://github.com/Instrument/instrument-sans, `fonts/ttf/` | `735badeb8b2046cee6f5e1226412ab6c29db04accbca413af03d70e991dce10d` |
| `InstrumentSans-OFL.txt` | Instrument Sans's licence | | `OFL.txt` of the same repository | |

Downloaded on 2026-12-11. Each file was checked before it was added: TrueType outlines, the family and weight in its name and OS/2 tables, and the OFL 1.1 notice in its name table.

Note for the code: the static Inter files name their family "Inter Medium" and "Inter SemiBold" in the legacy name fields (the typographic family is "Inter"). Use the `Typeface::Ptr` that `createSystemTypefaceFor` returns for each file directly; do not look the fonts up by family name.
