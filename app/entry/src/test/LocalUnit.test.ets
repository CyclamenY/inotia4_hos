import { describe, expect, it } from '@ohos/hypium';
import {
  AvoidAreaLike,
  computeLetterboxViewport,
  computeSafeInsetsFromAvoidArea,
  ExitButtonPair,
  formatTouchLabel,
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
  });
}
