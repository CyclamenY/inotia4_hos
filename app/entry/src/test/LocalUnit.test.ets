import { describe, expect, it } from '@ohos/hypium';
import {
  AvoidAreaLike,
  clampGameLiftPercent,
  computeGameControlSideRatio,
  computeGameSafeInsets,
  computeLetterboxViewport,
  computeSafeInsetsFromAvoidArea,
  ExitButtonPair,
  formatTouchLabel,
  GAME_INSET_16_10,
  GAME_INSET_16_9,
  GAME_INSET_3_2,
  GAME_INSET_ARC,
  GAME_INSET_CUSTOM,
  GAME_INSET_OFF,
  gameInsetModeLabel,
  mergeSafeInsets,
  parseExitButtons,
  pxToVpSafe,
  SafeInsetsPx,
  ViewportRect
} from '../main/ets/common/ShellUtils';

export default function localUnitTest() {
  describe('ShellUtilsLocalTest', () => {
    it('computesPillarboxForWideScreen', 0, () => {
      // Mate 80-style wide landscape screen (2400x1080) hosting a 16:9 game viewport.
      const rect: ViewportRect = computeLetterboxViewport(2400, 1080, 16 / 9);
      expect(rect.height).assertEqual(1080);
      expect(rect.width).assertEqual(1920);
      expect(rect.x).assertEqual(240);
      expect(rect.y).assertEqual(0);
    });

    it('computesLetterboxForTallScreen', 0, () => {
      const rect: ViewportRect = computeLetterboxViewport(1200, 1000, 16 / 9);
      expect(rect.width).assertEqual(1200);
      expect(rect.height).assertEqual(675);
      expect(rect.x).assertEqual(0);
      expect(rect.y).assertEqual(162);
    });

    it('returnsZeroRectForInvalidDimensions', 0, () => {
      const rect: ViewportRect = computeLetterboxViewport(0, 1080, 16 / 9);
      expect(rect.width).assertEqual(0);
      expect(rect.height).assertEqual(0);
    });

    it('formatsTouchCoordinatesAsRoundedPixels', 0, () => {
      expect(formatTouchLabel('DOWN', 123.6, 45.2)).assertEqual('DOWN: (124, 45)');
    });

    it('computesAndMergesSafeInsetsFromAvoidAreas', 0, () => {
      const cutout: AvoidAreaLike = {
        visible: false,
        leftRect: { left: 0, top: 200, width: 118, height: 120 },
        topRect: { left: 0, top: 0, width: 0, height: 0 },
        rightRect: { left: 0, top: 0, width: 0, height: 0 },
        bottomRect: { left: 0, top: 0, width: 0, height: 0 }
      };
      const sysHidden: AvoidAreaLike = {
        visible: false,
        leftRect: { left: 0, top: 0, width: 0, height: 0 },
        topRect: { left: 0, top: 0, width: 2848, height: 96 },
        rightRect: { left: 0, top: 0, width: 0, height: 0 },
        bottomRect: { left: 0, top: 0, width: 0, height: 0 }
      };
      const sysVisible: AvoidAreaLike = {
        visible: true,
        leftRect: { left: 0, top: 0, width: 0, height: 0 },
        topRect: { left: 0, top: 0, width: 2848, height: 48 },
        rightRect: { left: 0, top: 0, width: 0, height: 0 },
        bottomRect: { left: 0, top: 0, width: 0, height: 0 }
      };

      const a: SafeInsetsPx = computeSafeInsetsFromAvoidArea(cutout, false);
      const b: SafeInsetsPx = computeSafeInsetsFromAvoidArea(sysHidden, true);
      const c: SafeInsetsPx = computeSafeInsetsFromAvoidArea(sysVisible, true);
      const merged: SafeInsetsPx = mergeSafeInsets(mergeSafeInsets(a, b), c);
      expect(merged.left).assertEqual(118);
      expect(merged.top).assertEqual(48);
      expect(merged.right).assertEqual(0);
      expect(merged.bottom).assertEqual(0);
      expect(pxToVpSafe(118, 3)).assertEqual(39);
    });

    it('parsesExitButtonLabelsWithFallback', 0, () => {
      const zh: ExitButtonPair = parseExitButtons('是|否');
      expect(zh.confirmLabel).assertEqual('是');
      expect(zh.cancelLabel).assertEqual('否');

      const empty: ExitButtonPair = parseExitButtons('');
      expect(empty.confirmLabel).assertEqual('确定');
      expect(empty.cancelLabel).assertEqual('取消');
    });

    it('computesSymmetricGameSafeInsetsForAspectPresets', 0, () => {
      const sys: SafeInsetsPx = { left: 84, top: 0, right: 0, bottom: 0 };

      const offInsets: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_OFF, 0);
      expect(offInsets.left).assertEqual(84);
      expect(offInsets.top).assertEqual(0);
      expect(offInsets.right).assertEqual(0);
      expect(offInsets.bottom).assertEqual(0);

      // 16:9 inside 2848x1320 -> width 2347, pillarbox (2848 - 2347) / 2 = 250
      const w169: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_16_9, 0);
      expect(w169.left).assertEqual(250);
      expect(w169.right).assertEqual(250);
      expect(w169.top).assertEqual(0);
      expect(w169.bottom).assertEqual(0);

      // 16:10 inside 2848x1320 -> width 2112, pillarbox (2848 - 2112) / 2 = 368
      const w1610: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_16_10, 0);
      expect(w1610.left).assertEqual(368);
      expect(w1610.right).assertEqual(368);

      // 3:2 inside 2848x1320 -> width 1980, pillarbox (2848 - 1980) / 2 = 434
      const w32: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_3_2, 0);
      expect(w32.left).assertEqual(434);
      expect(w32.right).assertEqual(434);
    });

    it('handlesCustomClampingNarrowScreensAndCutoutFloors', 0, () => {
      const sys: SafeInsetsPx = { left: 84, top: 12, right: 0, bottom: 20 };

      // Custom 10% of 2848 = 285 symmetric; preserves top/bottom
      const c10: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_CUSTOM, 10);
      expect(c10.left).assertEqual(285);
      expect(c10.right).assertEqual(285);
      expect(c10.top).assertEqual(12);
      expect(c10.bottom).assertEqual(20);

      // Custom clamped: <=0 falls back to raw system insets; >22% caps at 22% (627px)
      const cZero: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_CUSTOM, -5);
      expect(cZero.left).assertEqual(84);
      expect(cZero.right).assertEqual(0);

      const cMax: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_CUSTOM, 99);
      expect(cMax.left).assertEqual(627);
      expect(cMax.right).assertEqual(627);

      // 4:3 foldable inner screen adds zero extra margin in 16:9 mode
      const fold: SafeInsetsPx = computeGameSafeInsets(sys, 2200, 1650, GAME_INSET_16_9, 0);
      expect(fold.left).assertEqual(84);
      expect(fold.right).assertEqual(0);

      // Cutout larger than preset target never shrinks below physical cutout
      const deepCutout: SafeInsetsPx = { left: 300, top: 0, right: 0, bottom: 0 };
      const floored: SafeInsetsPx = computeGameSafeInsets(deepCutout, 2848, 1320, GAME_INSET_16_9, 0);
      expect(floored.left).assertEqual(300);
      expect(floored.right).assertEqual(300);

      // Right-edge cutout dominance is mirrored symmetrically when margin is active
      const rightCutout: SafeInsetsPx = { left: 0, top: 0, right: 320, bottom: 0 };
      const rightFloored: SafeInsetsPx = computeGameSafeInsets(rightCutout, 2848, 1320, GAME_INSET_16_9, 0);
      expect(rightFloored.left).assertEqual(320);
      expect(rightFloored.right).assertEqual(320);

      // Exact 16:9 screen adds zero extra margin in 16:9 mode
      const exact169: SafeInsetsPx = computeGameSafeInsets(sys, 1920, 1080, GAME_INSET_16_9, 0);
      expect(exact169.left).assertEqual(84);
      expect(exact169.right).assertEqual(0);

      // Ultra-wide screen (3200x1000) caps 3:2 target (850px) at floor(3200 * 0.25) = 800px
      const capped: SafeInsetsPx = computeGameSafeInsets(sys, 3200, 1000, GAME_INSET_3_2, 0);
      expect(capped.left).assertEqual(800);
      expect(capped.right).assertEqual(800);

      // Non-finite custom percent falls back to raw system insets
      const nanPct: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_CUSTOM, Number.NaN);
      expect(nanPct.left).assertEqual(84);
      expect(nanPct.right).assertEqual(0);
      const infPct: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 1320, GAME_INSET_CUSTOM, Number.POSITIVE_INFINITY);
      expect(infPct.left).assertEqual(84);
      expect(infPct.right).assertEqual(0);

      // Invalid dimensions return raw clamped system insets
      const badW: SafeInsetsPx = computeGameSafeInsets(sys, 0, 1320, GAME_INSET_16_9, 0);
      expect(badW.left).assertEqual(84);
      expect(badW.right).assertEqual(0);
      const badH: SafeInsetsPx = computeGameSafeInsets(sys, 2848, 0, GAME_INSET_16_9, 0);
      expect(badH.left).assertEqual(84);
      expect(badH.right).assertEqual(0);
      const badNaN: SafeInsetsPx = computeGameSafeInsets(sys, Number.NaN, 1320, GAME_INSET_16_9, 0);
      expect(badNaN.left).assertEqual(84);
      expect(badNaN.right).assertEqual(0);

      expect(gameInsetModeLabel(GAME_INSET_OFF)).assertEqual('Off');
      expect(gameInsetModeLabel(GAME_INSET_16_9)).assertEqual('16:9');
      expect(gameInsetModeLabel(GAME_INSET_16_10)).assertEqual('16:10');
      expect(gameInsetModeLabel(GAME_INSET_3_2)).assertEqual('3:2');
      expect(gameInsetModeLabel(GAME_INSET_CUSTOM)).assertEqual('Custom');
      expect(gameInsetModeLabel(GAME_INSET_ARC)).assertEqual('Arc');

      // Control ratios for Option B ControlObject offsets
      expect(computeGameControlSideRatio(2848, 1320, GAME_INSET_OFF, 0)).assertEqual(0);
      expect(Math.round(computeGameControlSideRatio(2848, 1320, GAME_INSET_16_9, 0) * 2848)).assertEqual(250);
      expect(Math.round(computeGameControlSideRatio(2848, 1320, GAME_INSET_CUSTOM, 12) * 2848)).assertEqual(342);
      expect(computeGameControlSideRatio(2200, 1650, GAME_INSET_16_9, 0)).assertEqual(0);
      expect(computeGameControlSideRatio(3200, 1000, GAME_INSET_3_2, 0)).assertEqual(0.25);

      expect(clampGameLiftPercent(-3)).assertEqual(0);
      expect(clampGameLiftPercent(Number.NaN)).assertEqual(0);
      expect(clampGameLiftPercent(8.6)).assertEqual(9);
      expect(clampGameLiftPercent(99)).assertEqual(25);
    });
  });
}
