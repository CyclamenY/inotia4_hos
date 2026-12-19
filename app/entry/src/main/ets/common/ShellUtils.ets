export const DISCLAIMER_DISMISSED_EVENT: string = 'inotia4_disclaimer_dismissed';
export const DISCLAIMER_DURATION_MS: number = 2500;

export interface ViewportRect {
  x: number;
  y: number;
  width: number;
  height: number;
}

export interface AvoidRectLike {
  left: number;
  top: number;
  width: number;
  height: number;
}

export interface AvoidAreaLike {
  visible: boolean;
  leftRect: AvoidRectLike;
  topRect: AvoidRectLike;
  rightRect: AvoidRectLike;
  bottomRect: AvoidRectLike;
}

export interface SafeInsetsPx {
  left: number;
  top: number;
  right: number;
  bottom: number;
}

export interface ExitButtonPair {
  confirmLabel: string;
  cancelLabel: string;
}

function clampEdgePx(value: number): number {
  if (!Number.isFinite(value) || value <= 0) {
    return 0;
  }
  return Math.round(value);
}

export function computeSafeInsetsFromAvoidArea(
  area: AvoidAreaLike | undefined,
  requireVisible: boolean = false
): SafeInsetsPx {
  if (area === undefined) {
    return { left: 0, top: 0, right: 0, bottom: 0 };
  }
  if (requireVisible && !area.visible) {
    return { left: 0, top: 0, right: 0, bottom: 0 };
  }
  return {
    left: clampEdgePx(area.leftRect.width),
    top: clampEdgePx(area.topRect.height),
    right: clampEdgePx(area.rightRect.width),
    bottom: clampEdgePx(area.bottomRect.height)
  };
}

export function mergeSafeInsets(a: SafeInsetsPx, b: SafeInsetsPx): SafeInsetsPx {
  return {
    left: Math.max(clampEdgePx(a.left), clampEdgePx(b.left)),
    top: Math.max(clampEdgePx(a.top), clampEdgePx(b.top)),
    right: Math.max(clampEdgePx(a.right), clampEdgePx(b.right)),
    bottom: Math.max(clampEdgePx(a.bottom), clampEdgePx(b.bottom))
  };
}

export function pxToVpSafe(px: number, densityPixels: number): number {
  if (!Number.isFinite(px) || px <= 0) {
    return 0;
  }
  const scale: number = Number.isFinite(densityPixels) && densityPixels > 0 ? densityPixels : 3;
  return Math.round(px / scale);
}

export function parseExitButtons(buttonLabels: string): ExitButtonPair {
  const parts: string[] = buttonLabels.split('|');
  const first: string = parts.length > 0 ? parts[0].trim() : '';
  const second: string = parts.length > 1 ? parts[1].trim() : '';
  return {
    confirmLabel: first.length > 0 ? first : '确定',
    cancelLabel: second.length > 0 ? second : '取消'
  };
}

/**
 * Computes an aspect-preserving letterboxed viewport inside a screen surface.
 * Used to prepare landscape 4:3 / 16:9 game scaling on Mate 80 Pro Max screens.
 */
export function computeLetterboxViewport(
  surfaceWidth: number,
  surfaceHeight: number,
  targetAspect: number
): ViewportRect {
  if (surfaceWidth <= 0 || surfaceHeight <= 0 || targetAspect <= 0) {
    return { x: 0, y: 0, width: 0, height: 0 };
  }

  const surfaceAspect: number = surfaceWidth / surfaceHeight;
  if (surfaceAspect > targetAspect) {
    const scaledWidth: number = Math.round(surfaceHeight * targetAspect);
    const offsetX: number = Math.floor((surfaceWidth - scaledWidth) / 2);
    return { x: offsetX, y: 0, width: scaledWidth, height: Math.round(surfaceHeight) };
  }

  const scaledHeight: number = Math.round(surfaceWidth / targetAspect);
  const offsetY: number = Math.floor((surfaceHeight - scaledHeight) / 2);
  return { x: 0, y: offsetY, width: Math.round(surfaceWidth), height: scaledHeight };
}

export function formatTouchLabel(eventName: string, x: number, y: number): string {
  return `${eventName}: (${Math.round(x)}, ${Math.round(y)})`;
}

export function touchTypeToLabel(touchType: TouchType): string {
  if (touchType === TouchType.Down) {
    return 'DOWN';
  }
  if (touchType === TouchType.Move) {
    return 'MOVE';
  }
  if (touchType === TouchType.Up) {
    return 'UP';
  }
  if (touchType === TouchType.Cancel) {
    return 'CANCEL';
  }
  return 'UNKNOWN';
}
