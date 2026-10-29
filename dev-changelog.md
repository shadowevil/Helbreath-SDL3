## Death dialog: no empty scrollbar (HB-0766)

### Client

**Fixed**
- HB-0766: the "You Have Died" dialog no longer draws an empty scrollbar track. `revive_dialog::page_content_height` reported 76 px (panel height minus a guessed 44 px headroom), taller than the real interior viewport, so `scroll_view` counted it as overflowing. It now reports 0 through one `fits_viewport` constant (the dialog lays out against the viewport itself), replacing `viewport_headroom` and `content_region_height`. The dialog base was correct and is unchanged; the Settings Hotkeys tab still shows its scrollbar when it overflows.
