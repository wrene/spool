# Spool

Set up, monitor, print, and scan with USB and CUPS printers on Omarchy.

![Spool](screenshot.png)

Spool detects plugged-in USB and network printers automatically, lets you add them to CUPS with an installed driver or local `.ppd` file, displays live CMYK toner/supply levels (via IPP and SNMP Printer-MIB), loaded paper size, health alerts, and a rich print queue with real document titles, page progress, hold/resume, cancel-all, and recent-job reprinting. Drag and drop any PDF, image, or text file onto the window to print with copies, color/monochrome, duplex, paper size, and page range options, print a standard or CMYK color calibration test page, manage printer defaults inline, scan documents from AirScan/eSCL multifunction printers, and receive privacy-safe desktop notifications over D-Bus. It follows the Omarchy theme, Hyprland window rounding, and desktop language live.

## Shortcuts

| Key | Action |
| --- | --- |
| `Space` | Set up selected detected printer, or print a test page |
| `O` | Print a file |
| `N` | Add a printer |
| `T` | Print test page (press twice to confirm) |
| `C` | Print CMYK color test page |
| `P` | Pause or resume printer |
| `W` | Open printer web page |
| `E` | Toggle printer settings & defaults |
| `S` / `Tab` | Switch Printer and Scan tabs |
| `X` | Cancel selected print job |
| `D` | Set as default printer |
| `Delete` | Remove selected printer |
| `R` | Refresh printers |
| `J` / `K` / `Up` / `Down` | Select printer |
| `?` | Show or hide the shortcuts |
| `Q` | Quit |

## Build and test

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Requires CUPS (`cups`, `cups-filters`), `avahi`, and `cups-pk-helper` (or `polkit` for `pkexec lpadmin`) for adding, pausing, or removing printers. Multi-page feeder PDF scans optionally use `pdfunite` (`poppler`).

## USB toner status (Dell / Fuji Xerox HBPL)

Spool reads live CMYK toner levels over USB from printers that embed a Base64 `STS:` block in their IEEE 1284 Device ID (such as the Dell C1660w). To allow unprivileged read-only queries on `/dev/usb/lp*`, install the bundled udev rule:

```bash
sudo install -m 0644 share/70-spool-usb-status.rules /etc/udev/rules.d/70-spool-usb-status.rules
sudo udevadm control --reload-rules && sudo udevadm trigger --subsystem-match=usbmisc
```

## Companion repos

- **Omarchy bar widget:** `../spool-plugin` (`wrene.spool`)
- **Dell C1660w driver (`foo2hbpl1` + PPD, GPL-2.0):** `../dell-c1660w-driver`

