# Spool

Set up and manage USB and CUPS printers on Omarchy.

![Spool](screenshot.png)

Spool detects plugged-in USB printers automatically, lets you add USB or network printers to CUPS with an installed driver or a local `.ppd` file, prints test pages, switches the default printer, pauses or resumes queues, and cancels active print jobs. It follows the Omarchy theme, Hyprland window rounding, and desktop language live.

## Shortcuts

| Key | Action |
| --- | --- |
| `Space` | Set up selected detected printer, or print a test page |
| `N` | Add a printer |
| `T` | Print test page |
| `D` | Set as default printer |
| `P` | Pause or resume printer |
| `Delete` | Remove selected printer |
| `R` | Refresh printers |
| `Up` / `Down` | Select printer |
| `?` | Show or hide the shortcuts |
| `Q` | Quit |

## Build and test

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Requires CUPS (`cups`, `cups-filters`) and `cups-pk-helper` (or `polkit` for `pkexec lpadmin`) for adding, pausing, or removing printers.
