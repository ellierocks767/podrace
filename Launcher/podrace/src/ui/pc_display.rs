//! Local PC display settings.

use super::*;

/// How this player's PC game is shown. `saved` names the size from the game's own options.
#[allow(dead_code)]
pub(super) fn pc_display_options(ui: &mut egui::Ui, s: &mut settings::Settings, saved: &str) {
    row(ui, "Resolution", |ui| {
        let mut modes = vec![(None, saved.to_owned())];
        modes.extend(
            pc::RESOLUTIONS
                .iter()
                .map(|&(w, h)| (Some((w, h)), format!("{w} × {h}"))),
        );
        combo(ui, "pc_resolution", &mut s.pc_resolution, modes).on_hover_text(
            "How sharply the game draws. 640 × 480 is softer, like GameCube, and can look smoother \
             in motion. The picture is always 4:3, with black bars on a wider screen instead of \
             stretching.",
        );
    });
    if !pc::WINE && !s.pc_windowed {
        row(ui, "Refresh rate", |ui| {
            let mut rates = vec![(None, "Automatic (best)".to_owned())];
            rates.extend([60, 120, 144, 165, 240].map(|hz| {
                // 60 fps can't be even on the others without variable refresh.
                let note = if hz % 60 == 0 { "" } else { " (G-Sync/FreeSync only)" };
                (Some(hz), format!("{hz} Hz{note}"))
            }));
            combo(ui, "pc_refresh", &mut s.pc_refresh, rates).on_hover_text(
                "The game runs at 60 fps. Automatic picks a rate that shows it evenly, and uses \
                 G-Sync or FreeSync when it's on. Without them, 144 and 165 Hz stutter.",
            );
        });
    }
    ui.horizontal_wrapped(|ui| {
        if !s.pc_windowed {
            ui.checkbox(&mut s.pc_vsync, "VSync")
                .on_hover_text("Never tears. Off, it can feel a little quicker but may tear.");
        }
        ui.checkbox(&mut s.pc_windowed, "Windowed");
    });
}
