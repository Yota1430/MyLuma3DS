The Japanese texts of the Rosalina menu.

- `ja.py`: English text -> Japanese text. The placeholders (`%lu` etc.) must be the same and in the same order.
- `make_lang.py`: makes `source/lang_ja.c` from `ja.py` and the font. Run `python make_lang.py mplus_j10r.bdf` after a change.
- Font: `mplus_j10r.bdf` from M+ BITMAP FONTS 2.2.4 (`LICENSE_MPLUS.txt`). Only the characters in use are included.
