# 字体

`tools/generate_fonts.py` 用这两个开源字体生成点阵字库，字体文件不提交到仓库，下载后放在本目录：

| 文件 | 用途 | 来源 | 许可 |
|------|------|------|------|
| `DejaVuSansCondensed.ttf` | 英文、数字、音标 | [DejaVu Fonts 2.37](https://github.com/dejavu-fonts/dejavu-fonts/releases/tag/version_2_37) | Bitstream Vera 许可（DejaVu 改动为公有领域） |
| `NotoSansCJKsc-Medium.otf` | 中文与符号 | [noto-cjk](https://github.com/notofonts/noto-cjk/tree/main/Sans/OTF/SimplifiedChinese) | SIL OFL 1.1 |
| `NotoSerifCJKsc-SemiBold.otf` | 书页风界面的衬线中文 (标题、释义) | [noto-cjk](https://github.com/notofonts/noto-cjk/tree/main/Serif/OTF/SimplifiedChinese) | SIL OFL 1.1 |
| `Lora[wght].ttf`、`Lora-Italic[wght].ttf` | 书页风界面的衬线英文 (单词、例句) | [google/fonts](https://github.com/google/fonts/tree/main/ofl/lora) | SIL OFL 1.1 |

GitHub Actions 编译固件时会自动下载这些字体并运行 `generate_fonts.py`, 所以仓库里的 `font_data.cpp` 不需要手动更新。
