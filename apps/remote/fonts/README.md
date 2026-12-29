# QuadREC Remote fonts

The three LVGL binary subsets were generated from [Noto Sans TC Medium 2.004](https://github.com/notofonts/noto-cjk/blob/Sans2.004/Sans/SubsetOTF/TC/NotoSansTC-Medium.otf). © 2014–2021 Adobe (http://www.adobe.com/). The font and the modified subsets use the [SIL Open Font License 1.1](OFL.txt). Include this notice and the license with redistributed firmware and simulators.

The 24 and 29 px fonts use printable ASCII and the non-ASCII characters in the Remote application sources. The 124 px font is for the timer. These are data files, independent of the Flight display library.

To update after an edit to user-facing strings, install `lv_font_conv@1.5.3` locally and run the following from the repository root. Both source inputs are checked before generation.

```sh
node tools/remote-fonts.mjs /path/to/NotoSansTC-Medium.otf /path/to/node_modules/lv_font_conv/lv_font_conv.js
```
