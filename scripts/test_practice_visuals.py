"""Host contracts for global practice markers and HUD collision fixes."""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]


class PracticeVisualContracts(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.setting_ids = (ROOT / "include/susamune/settings_list.h").read_text()
        cls.descs = (ROOT / "src/settings_descs.inc").read_text()
        cls.settings = (ROOT / "src/settings.cpp").read_text()
        cls.menu = (ROOT / "src/menu.cpp").read_text()
        cls.source = (ROOT / "src/practice_visuals.cpp").read_text()
        cls.main = (ROOT / "src/main.cpp").read_text()
        cls.patches = (ROOT / "scripts/patches.py").read_text()
        cls.mem2 = (ROOT / "include/susamune/mem2_map.h").read_text()
        cls.addresses = (ROOT / "include/susamune/addresses.hxx").read_text()

    def test_existing_values_keep_their_pr5_meanings(self) -> None:
        rows = re.findall(r"X\((SETTING_[A-Z0-9_]+),", self.setting_ids)
        self.assertLess(rows.index("SETTING_PINNA_HIDDEN_ITEMS"),
                        rows.index("SETTING_RNG_FAVORITES"))
        self.assertLess(rows.index("SETTING_ENEMY_HURTBOXES"),
                        rows.index("SETTING_RNG_FAVORITES"))
        self.assertEqual(rows[118:121], [
            "SETTING_HIDDEN_ITEM_LABELS",
            "SETTING_HURTBOX_TARGET",
            "SETTING_RICCO_RACE_CHECKPOINTS",
        ])
        self.assertIn("0, 45, 46, 47,       // hidden items", self.settings)
        self.assertIn("0, 48, 49, 50,       // hurtbox mode", self.settings)
        self.assertIn(
            'SCHOICE("Hidden fruit and coins", 0, CHOICES_HIDDEN_ITEMS, '
            'SETTING_CAT_UI)', self.descs)
        self.assertIn(
            'SCHOICE("Enemy hurtboxes", 0, CHOICES_HURTBOX_MODE, '
            'SETTING_CAT_UI)', self.descs)
        self.assertIn(
            'SBOOL("Hidden item labels", 1, SETTING_CAT_UI)', self.descs)
        self.assertIn("SUSAMUNE_CONFIG_SETTINGS_SIZE         0x00000088u",
                      self.mem2)
        self.assertIn("SUSAMUNE_CONFIG_BINDS_OFFSET          0x00000088u",
                      self.mem2)
        self.assertIn("SUSAMUNE_CONFIG_BINDS_SIZE            0x00000038u",
                      self.mem2)
        self.assertIn("SUSAMUNE_CONFIG_INPUT_OFFSET          0x000000C0u",
                      self.mem2)

    def test_visual_rows_have_a_dedicated_practice_page(self) -> None:
        practice = self.menu.split(
            "const u8 kDisplayPracticeSettings[]", 1
        )[1]
        practice = practice.split("};", 1)[0]
        for setting in (
            "SETTING_PINNA_HIDDEN_ITEMS",
            "SETTING_HIDDEN_ITEM_LABELS",
            "SETTING_ENEMY_HURTBOXES",
            "SETTING_HURTBOX_TARGET",
            "SETTING_RICCO_RACE_CHECKPOINTS",
        ):
            self.assertIn(setting, practice)

    def test_hidden_display_is_global_and_filters_fruit_and_coins(self) -> None:
        self.assertNotIn("TGameSequence::AREA_PINNABEACH", self.source)
        self.assertIn('strcmp(actor->mRegisterName, "WaterHitHideObj")',
                      self.source)
        self.assertIn('strcmp(actor->mRegisterName, "MapSmoke")', self.source)
        self.assertIn("hide->mAllowReveal", self.source)
        self.assertIn("hide->mHiddenObj", self.source)
        self.assertIn("HIDDEN_ITEMS_FRUIT", self.source)
        self.assertIn("HIDDEN_ITEMS_COINS", self.source)
        self.assertIn("SETTING_HIDDEN_ITEM_LABELS", self.source)
        self.assertIn("if (labels)", self.source)
        for label in ("COIN", "COCONUT", "PAPAYA", "PINEAPPLE", "DURIAN",
                      "BANANA", "PEPPER"):
            self.assertIn(f'"{label}"', self.source)

    def test_hurtbox_modes_keep_eely_teeth_useful(self) -> None:
        self.assertIn("HURTBOX_WIREFRAME", self.source)
        self.assertIn("HURTBOX_TRANSPARENT", self.source)
        self.assertIn("HURTBOX_SOLID", self.source)
        self.assertIn("menu->fillPoly(lower, 8, color)", self.source)
        self.assertIn("actor->mReceiveRadius", self.source)
        self.assertIn("actor->mReceiveHeight", self.source)
        self.assertNotIn("actor->mAttackRadius", self.source)
        self.assertIn("HURTBOX_EELY_TEETH", self.source)
        self.assertIn("actor->mObjectID != kEelTooth", self.source)
        self.assertIn("SUSAMUNE_VT_BOSS_EEL", self.source)
        self.assertIn("SUSAMUNE_VT_BOSS_EEL_BODY_COLLISION", self.source)
        self.assertIn("0x803dd4f4u, 0x803b8e1cu, 0x803b0c3cu",
                      self.addresses)
        self.assertIn("0x803dd80cu, 0x803b9134u, 0x803b0f54u",
                      self.addresses)
        self.assertIn("Clip before feeding GX", self.source)
        self.assertIn("menu->fillPoly(quad, 4, color)", self.source)
        self.assertIn("fillSafe = fillSafe && maxX - minX <= 400", self.source)
        self.assertIn("if (fillSafe && mode == HURTBOX_SOLID)", self.source)
        self.assertNotIn("menu->strokePoly(lower, 8, line)", self.source)

    def test_ricco_2_draws_the_live_retail_checkpoint_cubes(self) -> None:
        self.assertIn("TGameSequence::AREA_RICOEX0", self.source)
        self.assertIn("gpCubeFastA", self.source)
        self.assertIn("gpCubeFastB", self.source)
        self.assertIn("gpCubeFastC", self.source)
        self.assertIn("manager->getCubeInfo<TCubeGeneralInfo>()", self.source)
        self.assertIn("info->mChildren.begin()", self.source)
        self.assertIn('char label[] = "CP A"', self.source)
        cube = self.source.split("void drawRaceCube", 1)[1].split(
            "void drawRaceManager", 1
        )[0]
        self.assertIn("static const u8 kFaces[24]", cube)
        self.assertIn("JUtility::TColor fill(color.r, color.g, color.b, 48)",
                      cube)
        self.assertIn("drawClippedRaceFace(menu, projection, points, fill)",
                      cube)
        self.assertNotIn("drawSegment", cube)
        self.assertNotIn("fillSafe", cube)
        clipped = self.source.split("void drawClippedRaceFace", 1)[1].split(
            "void drawRaceCube", 1
        )[0]
        self.assertIn("projection.nearPlane", clipped)
        self.assertIn("projection.farPlane", clipped)
        self.assertEqual(clipped.count("clipRaceScreen("), 4)
        self.assertIn("twiceArea > kRaceFaceAlphaAreaBudget", clipped)
        self.assertIn("if (softened < 8) softened = 8", clipped)
        self.assertIn("JUtility::TColor(color.r, color.g, color.b, alpha)",
                      clipped)
        self.assertIn("menu->fillBox(x - 5, y - 1, 11, 3, color)",
                      self.source)
        self.assertIn("y - 8, 14, 14, color", self.source)

    def test_visual_assists_invalidate_before_retail_finishes(self) -> None:
        update = self.source.split("void update()", 1)[1].split(
            "void drawHudScreen", 1
        )[0]
        self.assertIn(
            "gSettings.get(SETTING_ENEMY_HURTBOXES) != HURTBOX_OFF",
            update,
        )
        self.assertIn(
            "gSettings.getBool(SETTING_RICCO_RACE_CHECKPOINTS)", update
        )
        self.assertEqual(update.count("ILing::invalidateForAssist();"), 1)
        visuals = self.main.index("PracticeVisuals::update();")
        direct = self.main.index("state = director->direct();", visuals)
        self.assertLess(visuals, direct)

    def test_load_zone_viewer_shows_retail_attack_overlap(self) -> None:
        zones = self.source.split("void drawLoadZones", 1)[1].split("const char *hiddenLabel", 1)[0]
        self.assertIn("zone->mAttackRadius + mario->mReceiveRadius", zones)
        self.assertIn("zone->mAttackHeight + mario->mReceiveHeight", zones)
        self.assertIn("base.y -= mario->mReceiveHeight", zones)
        for symbol in ("__vt__16TMapObjStartDemo", "__vt__18TMapObjChangeStage",
                       "__vt__25TMapObjChangeStageHipDrop"):
            for region in ("jp", "us", "pal"):
                self.assertIn(symbol + " =", (ROOT / f"maps/{region}.ld").read_text())
        self.assertIn("gSettings.overlayEnabled(SETTING_LOAD_ZONE_VIEWER)", self.source)

    def test_long_toast_remains_null_terminated(self) -> None:
        toast = self.menu.split("void Menu::toast(", 1)[1].split("void Menu::drawToast(", 1)[0]
        self.assertIn("strncpy(mToastBuf, msg, sizeof(mToastBuf) - 1)", toast)
        self.assertIn(r"mToastBuf[sizeof(mToastBuf) - 1] = '\0'", toast)

    def test_pinna_timer_shift_brackets_the_actual_retail_hud_draw(self) -> None:
        draw = self.source.split("void drawHudScreen", 1)[1].split(
            "void draw(Menu", 1
        )[0]
        self.assertLess(draw.index("shiftPinnaTimerPanel(screen)"),
                        draw.index("screen->draw(x, y, context)"))
        self.assertGreater(draw.index("shift.pane->add(0, -shift.y)"),
                           draw.index("screen->draw(x, y, context)"))
        shift = self.source.split("PaneShift shiftPinnaTimerPanel", 1)[1]
        shift = shift.split("}  // namespace", 1)[0]
        self.assertIn("timer->add(0, y)", shift)
        self.assertNotIn("balloon->add", shift)
        self.assertIn("gap >= kMissionCounterGap", shift)
        self.assertIn("TGameSequence::AREA_PINNABOSS", shift)
        self.assertIn("screen->search('\\0b_0')", shift)
        self.assertIn("screen->search('\\0t_0')", shift)
        self.assertIn("'jp': 0x80206770", self.patches)
        self.assertIn("'us': 0x80143f50", self.patches)
        self.assertIn("'pal': 0x80138b8c", self.patches)
        self.assertIn("'sym': 'susamuneDrawHudScreen'", self.patches)

        # Draw timing is fixed outside the protected timer implementation.
        qft = (ROOT / "src/qft_timer.cpp").read_text()
        self.assertNotIn("shiftPinnaTimerPanel", qft)

    def test_visuals_are_drawn_only_over_live_gameplay(self) -> None:
        self.assertIn("TApplication::CONTEXT_DIRECT_STAGE", self.source)
        self.assertIn("gpMarDirector->_260 == 0", self.source)
        self.assertIn("TMarDirector::STATE_GAME_STARTING", self.source)
        self.assertIn("PracticeVisuals::draw(gMenu)", self.main)
        self.assertIn("!WarpWheel::shown()", self.main)


if __name__ == "__main__":
    unittest.main()
