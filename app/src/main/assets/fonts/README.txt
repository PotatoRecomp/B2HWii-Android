Roboto-Medium.ttf: Roboto by Google, Apache License 2.0 (https://www.apache.org/licenses/LICENSE-2.0).
Copied from Dear ImGui misc/fonts. Used by the performance overlay.

The start screen's and the in-game menu's fonts (Look.java), each under the SIL Open Font License 1.1
(OFL-*.txt beside them):
  ShipporiMinchoB1-ExtraBold.ttf  Shippori Mincho B1, The Shippori Mincho Project Authors. Headings.
  ZenKakuGothicNew-Regular.ttf    Zen Kaku Gothic New, The Zen Kaku Gothic Project Authors. Text.
  ZenKakuGothicNew-Bold.ttf       (the same family, bold)
  YujiSyuku-Regular.ttf           Yuji Syuku, The Yuji Project Authors. The brush kanji.
From github.com/google/fonts (ofl/shipporiminchob1, ofl/zenkakugothicnew, ofl/yujisyuku, at 99c71a05dd6b,
2026-12-14), subset with fontTools to the Latin text the app's strings and lang/id.txt use and the kanji
the start screen and the in-game menu (PauseMenu.java) draw; hinting removed, names kept (none of the three
has a Reserved Font Name). A new kanji in their code needs the subset made again (the full fonts are 2-15 MB
each).
