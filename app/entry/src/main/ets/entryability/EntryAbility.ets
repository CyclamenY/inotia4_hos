import { AbilityConstant, UIAbility, Want } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { display, window } from '@kit.ArkUI';
import BuildProfile from 'entry/BuildProfile';
import inotia4Shell from 'libinotia4_shell.so';
import {
  AvoidAreaLike,
  AvoidRectLike,
  clampGameInsetPercent,
  clampGameLiftPercent,
  computeGameControlSideRatio,
  computeSafeInsetsFromAvoidArea,
  DISCLAIMER_DISMISSED_EVENT,
  GAME_INSET_ARC,
  GAME_INSET_CONFIG_CHANGED_EVENT,
  gameInsetModeLabel,
  mergeSafeInsets,
  SafeInsetsPx
} from '../common/ShellUtils';
import {
  createDefaultStagingUiState,
  RETRY_STAGING_EVENT,
  STAGING_UI_STATE_KEY,
  StagingUiState
} from '../common/RawfileBundleUtils';
import { ensureRawfileBundleStaged, StagingResult } from '../common/RawfileStager';

const HILOG_DOMAIN: number = 0x0000;
const HILOG_TAG: string = 'Inotia4Shell';

function toAvoidRectLike(rect: window.Rect): AvoidRectLike {
  return {
    left: rect.left,
    top: rect.top,
    width: rect.width,
    height: rect.height
  };
}

function toAvoidAreaLike(area: window.AvoidArea): AvoidAreaLike {
  return {
    visible: area.visible,
    leftRect: toAvoidRectLike(area.leftRect),
    topRect: toAvoidRectLike(area.topRect),
    rightRect: toAvoidRectLike(area.rightRect),
    bottomRect: toAvoidRectLike(area.bottomRect)
  };
}

export default class EntryAbility extends UIAbility {
  private mainWindow: window.Window | undefined = undefined;
  private cutoutInsets: SafeInsetsPx = { left: 0, top: 0, right: 0, bottom: 0 };
  private systemInsets: SafeInsetsPx = { left: 0, top: 0, right: 0, bottom: 0 };
  private navIndicatorInsets: SafeInsetsPx = { left: 0, top: 0, right: 0, bottom: 0 };
  private windowWidthPx: number = 0;
  private windowHeightPx: number = 0;
  private stagingInProgress: boolean = false;
  private stagingDone: boolean = false;
  private disclaimerDone: boolean = false;
  private runtimeConfigured: boolean = false;
  private isInForeground: boolean = false;
  private hasEnteredBackground: boolean = false;
  private abilityDestroyed: boolean = false;
  private stagingRunId: number = 0;
  private readonly retryStagingHandler = (): void => {
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Retrying rawfile bundle staging by user request');
    this.beginStartupStaging();
  };
  private readonly disclaimerDismissedHandler = (): void => {
    if (this.disclaimerDone) {
      return;
    }
    this.disclaimerDone = true;
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Disclaimer dismissed; checking runtime startup gate');
    this.tryConfigureRuntimeIfAllowed();
  };
  private readonly gameInsetConfigChangedHandler = (): void => {
    this.publishMergedSafeInsets();
  };
  private readonly windowSizeChangeListener = (size: window.Size): void => {
    if (size.width <= 0 || size.height <= 0) {
      return;
    }
    this.windowWidthPx = size.width;
    this.windowHeightPx = size.height;
    this.publishMergedSafeInsets();
  };
  private readonly avoidAreaListener = (data: window.AvoidAreaOptions): void => {
    if (data.type === window.AvoidAreaType.TYPE_CUTOUT) {
      this.cutoutInsets = computeSafeInsetsFromAvoidArea(toAvoidAreaLike(data.area), false);
      this.publishMergedSafeInsets();
    } else if (data.type === window.AvoidAreaType.TYPE_SYSTEM) {
      this.systemInsets = computeSafeInsetsFromAvoidArea(toAvoidAreaLike(data.area), true);
      this.publishMergedSafeInsets();
    } else if (data.type === window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR) {
      this.navIndicatorInsets = computeSafeInsetsFromAvoidArea(toAvoidAreaLike(data.area), true);
      this.publishMergedSafeInsets();
    }
  };

  private updateWindowSizeFallback(win: window.Window): void {
    try {
      const rect: window.Rect = win.getWindowProperties().windowRect;
      if (rect.width > 0 && rect.height > 0) {
        this.windowWidthPx = rect.width;
        this.windowHeightPx = rect.height;
        return;
      }
    } catch {
      hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to read windowRect');
    }
    try {
      const defDisplay: display.Display = display.getDefaultDisplaySync();
      this.windowWidthPx = defDisplay.width;
      this.windowHeightPx = defDisplay.height;
    } catch {
      hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to query display dimensions');
    }
  }

  private publishMergedSafeInsets(): void {
    const merged: SafeInsetsPx = mergeSafeInsets(
      mergeSafeInsets(this.cutoutInsets, this.systemInsets),
      this.navIndicatorInsets
    );
    // Keep nativeSetSafeInsets at pure physical system avoid areas so hardcoded
    // cutscene/menu buttons (e.g. SKIP in EVTSYSTEMPorting_Draw) never desync hitboxes.
    inotia4Shell.setSafeInsets(merged.left, merged.top, merged.right, merged.bottom);
    AppStorage.setOrCreate<SafeInsetsPx>('safeInsetsPx', merged);

    const storedMode: number | undefined = AppStorage.get<number>('gameInsetMode');
    const mode: number = storedMode !== undefined ? storedMode : GAME_INSET_ARC;
    const storedCustomPct: number | undefined = AppStorage.get<number>('gameInsetCustomPct');
    const customPct: number = clampGameInsetPercent(storedCustomPct !== undefined ? storedCustomPct : 0);
    const storedLiftPct: number | undefined = AppStorage.get<number>('gameLiftPct');
    const liftPct: number = clampGameLiftPercent(storedLiftPct !== undefined ? storedLiftPct : 0);
    const isArcMode: boolean = mode === GAME_INSET_ARC;
    const sideRatio: number = isArcMode ? 0 : computeGameControlSideRatio(
      this.windowWidthPx,
      this.windowHeightPx,
      mode,
      customPct
    );
    const liftRatio: number = isArcMode ? 0 : liftPct / 100;
    inotia4Shell.setPlayControlOffsets(sideRatio, liftRatio, isArcMode ? 1 : 0);
    const sidePctDisplay: number = Math.round(sideRatio * 100);
    const statusText: string = isArcMode
      ? 'Controls: Arc (Genshin-ref)'
      : `Controls: ${gameInsetModeLabel(mode)} (Side=${sidePctDisplay}% Lift=${liftPct}%)`;
    AppStorage.setOrCreate<string>('gameInsetStatusText', statusText);
    try {
      const defDisplay: display.Display = display.getDefaultDisplaySync();
      AppStorage.setOrCreate<number>('displayDensity', defDisplay.densityPixels);
    } catch {
      AppStorage.setOrCreate<number>('displayDensity', 3);
    }
    hilog.info(HILOG_DOMAIN, HILOG_TAG,
      'SafeInsets updated: sys=(L=%{public}d T=%{public}d R=%{public}d B=%{public}d) controls=(mode=%{public}s side=%{public}d%% lift=%{public}d%% win=%{public}dx%{public}d)',
      merged.left, merged.top, merged.right, merged.bottom,
      gameInsetModeLabel(mode), sidePctDisplay, liftPct,
      this.windowWidthPx, this.windowHeightPx);
  }

  private refreshWindowSafeInsets(win: window.Window): void {
    this.updateWindowSizeFallback(win);
    try {
      const cutout: window.AvoidArea = win.getWindowAvoidArea(window.AvoidAreaType.TYPE_CUTOUT);
      const sys: window.AvoidArea = win.getWindowAvoidArea(window.AvoidAreaType.TYPE_SYSTEM);
      const nav: window.AvoidArea = win.getWindowAvoidArea(window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR);
      this.cutoutInsets = computeSafeInsetsFromAvoidArea(toAvoidAreaLike(cutout), false);
      this.systemInsets = computeSafeInsetsFromAvoidArea(toAvoidAreaLike(sys), true);
      this.navIndicatorInsets = computeSafeInsetsFromAvoidArea(toAvoidAreaLike(nav), true);
      this.publishMergedSafeInsets();
    } catch {
      hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to query initial avoid area');
    }
  }

  private tryConfigureRuntimeIfAllowed(): void {
    if (this.runtimeConfigured || !this.stagingDone || !this.disclaimerDone || this.abilityDestroyed) {
      return;
    }
    if (this.hasEnteredBackground && !this.isInForeground) {
      hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Deferring configureRuntime until foreground');
      return;
    }
    this.runtimeConfigured = true;
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Configuring native runtime after staging check');
    inotia4Shell.configureRuntime(this.context.filesDir, this.context.abilityInfo.bundleName);
  }

  private beginStartupStaging(): void {
    if (this.abilityDestroyed || this.stagingInProgress || this.stagingDone) {
      return;
    }
    this.stagingInProgress = true;
    const runId: number = this.stagingRunId + 1;
    this.stagingRunId = runId;
    ensureRawfileBundleStaged(
      this.context,
      (): boolean => this.abilityDestroyed || runId !== this.stagingRunId
    ).then((result: StagingResult) => {
      if (runId !== this.stagingRunId) {
        return;
      }
      this.stagingInProgress = false;
      if (this.abilityDestroyed) {
        return;
      }
      hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Rawfile staging result=%{public}s msg=%{public}s',
        result.status, result.message);
      if (result.status === 'error' || result.status === 'cancelled') {
        return;
      }
      this.stagingDone = true;
      this.tryConfigureRuntimeIfAllowed();
    }).catch(() => {
      if (runId === this.stagingRunId) {
        this.stagingInProgress = false;
      }
      hilog.error(HILOG_DOMAIN, HILOG_TAG, 'Unexpected error in beginStartupStaging');
    });
  }

  onCreate(want: Want, launchParam: AbilityConstant.LaunchParam): void {
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'EntryAbility onCreate');
    this.abilityDestroyed = false;
    this.hasEnteredBackground = false;
    this.disclaimerDone = false;
    AppStorage.setOrCreate<StagingUiState>(STAGING_UI_STATE_KEY, createDefaultStagingUiState());
    AppStorage.setOrCreate<number>('gameInsetMode', GAME_INSET_ARC);
    AppStorage.setOrCreate<number>('gameInsetCustomPct', 0);
    AppStorage.setOrCreate<number>('gameLiftPct', 0);
    AppStorage.setOrCreate<string>('gameInsetStatusText', 'Controls: Arc (Genshin-ref)');
    this.context.eventHub.on(RETRY_STAGING_EVENT, this.retryStagingHandler);
    this.context.eventHub.on(DISCLAIMER_DISMISSED_EVENT, this.disclaimerDismissedHandler);
    this.context.eventHub.on(GAME_INSET_CONFIG_CHANGED_EVENT, this.gameInsetConfigChangedHandler);
    this.beginStartupStaging();
  }

  onDestroy(): void {
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'EntryAbility onDestroy');
    this.abilityDestroyed = true;
    this.context.eventHub.off(RETRY_STAGING_EVENT, this.retryStagingHandler);
    this.context.eventHub.off(DISCLAIMER_DISMISSED_EVENT, this.disclaimerDismissedHandler);
    this.context.eventHub.off(GAME_INSET_CONFIG_CHANGED_EVENT, this.gameInsetConfigChangedHandler);
    inotia4Shell.onAppDestroy();
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'EntryAbility onWindowStageCreate');
    windowStage.getMainWindow((err, win) => {
      if (err.code === 0) {
        this.mainWindow = win;
        win.setWindowLayoutFullScreen(true).catch(() => {
          hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to enable fullscreen layout');
        });
        win.setWindowSystemBarEnable([]).catch(() => {
          hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to hide system bars');
        });
        if (BuildProfile.DEBUG) {
          win.setWindowKeepScreenOn(true).then(() => {
            hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Debug mode: keepScreenOn enabled');
          }).catch(() => {
            hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to enable keepScreenOn');
          });
        }
        this.refreshWindowSafeInsets(win);
        try {
          win.on('avoidAreaChange', this.avoidAreaListener);
        } catch {
          hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to subscribe avoidAreaChange');
        }
        try {
          win.on('windowSizeChange', this.windowSizeChangeListener);
        } catch {
          hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to subscribe windowSizeChange');
        }
      }
    });

    windowStage.loadContent('pages/Index', (err) => {
      if (err.code !== 0) {
        hilog.error(HILOG_DOMAIN, HILOG_TAG, 'Failed to load content: %{public}s', JSON.stringify(err));
        return;
      }
      hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Succeeded in loading pages/Index');
    });
  }

  onWindowStageDestroy(): void {
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'EntryAbility onWindowStageDestroy');
    if (this.mainWindow !== undefined) {
      if (BuildProfile.DEBUG) {
        this.mainWindow.setWindowKeepScreenOn(false).catch(() => {
          hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to disable keepScreenOn');
        });
      }
      try {
        this.mainWindow.off('avoidAreaChange', this.avoidAreaListener);
      } catch {
        hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to unsubscribe avoidAreaChange');
      }
      try {
        this.mainWindow.off('windowSizeChange', this.windowSizeChangeListener);
      } catch {
        hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to unsubscribe windowSizeChange');
      }
      this.mainWindow = undefined;
    }
  }

  onForeground(): void {
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'EntryAbility onForeground');
    this.isInForeground = true;
    this.tryConfigureRuntimeIfAllowed();
    inotia4Shell.onAppForeground();
  }

  onBackground(): void {
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'EntryAbility onBackground');
    this.isInForeground = false;
    this.hasEnteredBackground = true;
    inotia4Shell.onAppBackground();
  }
}
