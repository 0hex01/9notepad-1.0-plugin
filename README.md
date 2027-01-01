<img src="https://raw.githubusercontent.com/0hex01/terminal9/main/.github/redbar.svg" width="100%" height="8">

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

![cc ihetrsMaj oiT eoo mholrrepit p rls M auy gcsnl inCiyC0silh ch gutpMeanr a x oefrl0pl.ote1re a.obIethd tshcue Ueictf rMtia.e irle-oowlsitnysnn p e dboucseycniht dLoi0he udhtrTleei IdrxwtM c0 h b 1ee](https://img.shields.io/badge/-cc_ihetrsMaj_oiT_eoo_mholrrepit_p_rls_M_auy_gcsnl_inCiyC0silh_ch_gutpMeanr_a_x_oefrl0pl%2Eote1re_a%2EobIethd_tshcue_Ueictf_rMtia%2Ee_irle--oowlsitnysnn_p_e_dboucseycniht_dLoi0he_udhtrTleei_IdrxwtM_c0_h_b_1ee-red)

<img src="https://raw.githubusercontent.com/0hex01/terminal9/main/.github/redbar.svg" width="100%" height="8">
