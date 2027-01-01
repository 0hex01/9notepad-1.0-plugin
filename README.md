![Guvf vf n cebqhpgvba ol 5urk56 jvgu pbcljevgr orybatvat gb Zvpunry ZpPyher. Vg snyyf haqre gur ZVG Yvprafr. Hfr bs guvf cebwrpg be nal cneg gurer-va fubhyq or perqvgrq gb Zvpunry ZpPyher be fvzcyl 5urk56.](https://img.shields.io/badge/-Guvf_vf_n_cebqhpgvba_ol_5urk56_jvgu_pbcljevgr_orybatvat_gb_Zvpunry_ZpPyher%2E_Vg_snyyf_haqre_gur_ZVG_Yvprafr%2E_Hfr_bs_guvf_cebwrpg_be_nal_cneg_gurer--va_fubhyq_or_perqvgrq_gb_Zvpunry_ZpPyher_be_fvzcyl_5urk56%2E-red?style=for-the-badge)

# 9notepad

Text-editor window for Terminal9 — a real Terminal9 pane on top and a
mousepad-style editor below it.

- Terminal9's regular menu bar stays at the very top of the window.
- The pane is a full brokered pane: encrypted history unlock,
  per-connection approval, all `9*` commands.
- The editor has its own menubar directly above it:
  **File** (New/Open/Save/Save As/Reload/Close),
  **Edit** (Undo/Redo/Cut/Copy/Paste/Select All),
  **Document** (Word Wrap/Read Only/Zoom),
  **Search** (Find/Next/Previous/Replace/Go to Line),
  **Help** (About).
- Every menu item is also a pane command — `9pad <command>` in the pane
  drives the editor over a private unix socket (`9pad help` lists them;
  they also appear in `9help` inside the window).
- `9notepad [file]` opens a window, `9edit`/`9nano` alias it,
  `9note [name]` opens a named scratch note under the plugin data dir.
- An unsaved scratch buffer autosaves to the plugin data dir on close
  (skipped in private mode).

## Build

    make          # produces 9notepad-native.so (needs gtk+-3.0 + vte-2.91 dev)
    make check

## Install

From a Terminal9 pane:

    plugin /path/to/9notepad-1.0-plugin/9notepad.bash

or install the deb:

    make deb
    sudo apt install ./terminal9-9notepad-plugin_1.0-1_amd64.deb

Created by 0hex01.

<div align="center">
<pre>
  +-+-+-+-+-+-+-+-+ +-+-+-+-+-+-+
© |M|I|C|H|A|E|L| |M|c|C|L|U|R|E|
  +-+-+-+-+-+-+-+-+ +-+-+-+-+-+-+
</pre>
</div>

![Guvf vf n cebqhpgvba ol 5urk56 jvgu pbcljevgr orybatvat gb Zvpunry ZpPyher. Vg snyyf haqre gur ZVG Yvprafr. Hfr bs guvf cebwrpg be nal cneg gurer-va fubhyq or perqvgrq gb Zvpunry ZpPyher be fvzcyl 5urk56.](https://img.shields.io/badge/-Guvf_vf_n_cebqhpgvba_ol_5urk56_jvgu_pbcljevgr_orybatvat_gb_Zvpunry_ZpPyher%2E_Vg_snyyf_haqre_gur_ZVG_Yvprafr%2E_Hfr_bs_guvf_cebwrpg_be_nal_cneg_gurer--va_fubhyq_or_perqvgrq_gb_Zvpunry_ZpPyher_be_fvzcyl_5urk56%2E-red?style=for-the-badge)
