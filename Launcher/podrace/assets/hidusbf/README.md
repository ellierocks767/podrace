# hidusbf

**hidusbf** (USB Mouse Rate Adjuster) is SweetLow's Windows filter driver for changing a USB device's
polling rate. Copyright © 2004–2024 SweetLow. Home page and newest version:
<https://github.com/LordOfMice/hidusbf>.

Podrace's launcher uses it on Windows to overclock the GameCube controller adapter (Wii U / Mayflash,
USB `057E:0337`) from 125 Hz to up to 1000 Hz, from *Controls → GameCube adapter*. The launcher installs
the driver and sets the rate the same way hidusbf's own Setup.exe does: the `hidusbf` service, the
adapter's `LowerFilters`, and a `bInterval` value in the adapter's driver key.

## What Podrace bundles

One file from hidusbf's `hidusbf.zip`, unmodified. It is compiled into the Windows launcher
(`podrace.exe`), and this folder ships beside it:

| File | From hidusbf.zip | Version | SHA-256 |
|---|---|---|---|
| `hidusbf.sys` | `DRIVER/AMD64_AS/NoPatch/hidusbf.sys` | 1.2.0.12, "Base Version - No Patching Drivers of USB Controllers" | `2f82cdeb36bdaa42ea1933a9b11f3b8e1bdb28e6d3e3da7e65b4631b3375412d` |

`README.ENG.TXT` is hidusbf's own readme from the same package, also unmodified. Both came from
hidusbf's repository at commit `8bfc7608d9a22e6adeaf35fb125d19da858af83a` (hidusbf.zip SHA-256
`f895c5935c6363afa00b20557b6096cef2b29daa97c1b399dceb85e5af855229`).

## Why this build

- **Signed.** The driver carries Microsoft's attestation signature (arranged by
  [Battle Beaver Customs](https://www.battlebeavercustoms.com/)), so 64-bit Windows loads it with
  Secure Boot on and no test mode.
- **Memory Integrity stays on.** This NoPatch build was rebuilt to meet Memory Integrity's
  requirements. hidusbf's patching builds, which edit Windows' USB controller drivers in memory to
  overclock Low Speed mice, need Memory Integrity off.
- **The adapter doesn't need patching.** It's a Full Speed USB device, and hidusbf's readme notes that
  Full Speed devices overclock without patching anything.

If you already run one of hidusbf's patching builds (say, for a mouse), Podrace keeps it and only sets
the adapter's rate.

## Credits

Thanks to SweetLow for hidusbf, and to Battle Beaver Customs for getting it signed. hidusbf isn't part of
Podrace and isn't covered by Podrace's GPL; it's distributed here as SweetLow publishes it.
