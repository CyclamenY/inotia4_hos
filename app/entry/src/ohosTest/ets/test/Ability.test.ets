import { describe, expect, it } from '@ohos/hypium';
import { computeLetterboxViewport, ViewportRect } from '../../../main/ets/common/ShellUtils';

export default function abilityTest() {
  describe('ShellInstrumentTest', () => {
    it('letterboxMatchesExpectedAspect', 0, () => {
      const rect: ViewportRect = computeLetterboxViewport(2400, 1080, 4 / 3);
      expect(rect.height).assertEqual(1080);
      expect(rect.width).assertEqual(1440);
      expect(rect.x).assertEqual(480);
      expect(rect.y).assertEqual(0);
    });
  });
}
