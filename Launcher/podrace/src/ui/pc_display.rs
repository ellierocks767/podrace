//! Local PC display settings.

use super::settings_page::choice;
use super::*;

/// How this player's PC game is shown. `saved` names the size from the game's own options.
pub(super) fn pc_display_options(ui: &mut egui::Ui, s: &mut settings::Settings, saved: &str) {
    let rates = !pc::WINE && !s.pc_windowed;
    ui.columns(2, |cols| {
        let mut modes = vec![(None, saved.to_owned())];
        modes.extend(
            pc::RESOLUTIONS
                .iter()
                .map(|&(w, h)| (Some((w, h)), format!("{w} × {h}"))),
        );
        choice(
            &mut cols[0],
            "Resolution",
            &mut s.pc_resolution,
            modes,
            "How sharply the game draws. 640 × 480 is softer, like GameCube, and can look smoother \
             in motion. The picture is always 4:3, with black bars on a wider screen instead of \
             stretching.",
        );
        if rates {
            let mut rates = vec![(None, "Automatic (best)".to_owned())];
            rates.extend([60, 120, 144, 165, 240].map(|hz| {
                // 60 fps can't be even on the others without variable refresh.
                let note = if hz % 60 == 0 { "" } else { " (G-Sync/FreeSync only)" };
                (Some(hz), format!("{hz} Hz{note}"))
            }));
            choice(
                &mut cols[1],
                "Refresh rate",
                &mut s.pc_refresh,
                rates,
                "The game runs at 60 fps. Automatic uses G-Sync or FreeSync when it's on, and may \
                 keep your highest rate when it can't tell. If motion stutters, pick 60 Hz, or 120 \
                 or 240 if your monitor has it.",
            );
        }
    });
    ui.columns(2, |cols| {
        setting_switch(
            &mut cols[0],
            "Windowed",
            &mut s.pc_windowed,
            "Plays in a window instead of filling the screen.",
        );
        if !s.pc_windowed {
            setting_switch(
                &mut cols[1],
                "VSync",
                &mut s.pc_vsync,
                "Never tears. Off, it can feel a little quicker but may tear.",
            );
        }
    });
}
