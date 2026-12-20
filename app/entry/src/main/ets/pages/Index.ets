import { common } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import BuildProfile from 'entry/BuildProfile';
import inotia4Shell from 'libinotia4_shell.so';
import {
  createDefaultStagingUiState,
  RETRY_STAGING_EVENT,
  STAGING_UI_STATE_KEY,
  StagingUiState
} from '../common/RawfileBundleUtils';
import {
  clampGameInsetPercent,
  clampGameLiftPercent,
  DISCLAIMER_DISMISSED_EVENT,
  DISCLAIMER_DURATION_MS,
  ExitButtonPair,
  formatTouchLabel,
  GAME_INSET_16_10,
  GAME_INSET_16_9,
  GAME_INSET_3_2,
  GAME_INSET_ARC,
  GAME_INSET_CONFIG_CHANGED_EVENT,
  GAME_INSET_CUSTOM,
  GAME_INSET_CUSTOM_MAX_PERCENT,
  GAME_INSET_OFF,
  GAME_LIFT_MAX_PERCENT,
  gameInsetModeLabel,
  parseExitButtons,
  pxToVpSafe,
  SafeInsetsPx,
  touchTypeToLabel
} from '../common/ShellUtils';

const HILOG_DOMAIN: number = 0x0000;
const HILOG_TAG: string = 'Inotia4Shell';
const SURFACE_ID: string = 'inotia4_surface';
const INPUT_POLL_INTERVAL_MS: number = 120;
const UNLIMITED_INPUT_MAX_LEN: number = 1024;
const DEBUG_HUD_ENABLED: boolean = BuildProfile.DEBUG;
const FILTER_LINEAR: number = 0;
const FILTER_SHARP_BILINEAR: number = 1;
const FILTER_MMPX: number = 2;
const FILTER_FSR: number = 3;

function textureFilterLabel(mode: number): string {
  if (mode === FILTER_LINEAR) {
    return 'GL_LINEAR';
  }
  if (mode === FILTER_SHARP_BILINEAR) {
    return 'Sharp-Bilinear';
  }
  if (mode === FILTER_MMPX) {
    return 'MMPX';
  }
  if (mode === FILTER_FSR) {
    return 'FSR 1.0';
  }
  return 'Unknown';
}

interface NativeTextInputPrompt {
  active: boolean;
  requestId: number;
  kind: number;
  textInputId: number;
  inputType: number;
  maxLength: number;
  secure: boolean;
  initialText: string;
  placeholder: string;
}

interface NativeExitPrompt {
  active: boolean;
  requestId: number;
  exitRequested: boolean;
  title: string;
  message: string;
  buttonLabels: string;
}

@Entry
@Component
struct Index {
  @StorageProp('safeInsetsPx') safeInsetsPx: SafeInsetsPx = { left: 0, top: 0, right: 0, bottom: 0 };
  @StorageProp('gameInsetStatusText') gameInsetStatusText: string = 'Controls: Arc (Genshin-ref)';
  @StorageProp('gameInsetMode') gameInsetMode: number = GAME_INSET_ARC;
  @StorageProp('gameInsetCustomPct') gameInsetCustomPct: number = 0;
  @StorageProp('gameLiftPct') gameLiftPct: number = 0;
  @StorageProp('displayDensity') displayDensity: number = 3;
  @StorageProp(STAGING_UI_STATE_KEY) stagingUiState: StagingUiState = createDefaultStagingUiState();
  @State shellStatus: string = 'Waiting for XComponent surface...';
  @State runtimeStatus: string = inotia4Shell.getRuntimeStatus();
  @State lastTouchText: string = 'Touch anywhere to test coordinates';
  @State nativeVersion: string = inotia4Shell.getShellVersion();
  @State probeResult: string = 'Sandbox runtime auto-starts when libgame.so is present';
  @State showHud: boolean = false;
  @State glesMajorVersion: number = inotia4Shell.getGlesMajorVersion();
  @State filterMode: number = inotia4Shell.getTextureFilterMode();
  @State effectiveFilterMode: number = inotia4Shell.getEffectiveTextureFilterMode();
  @State glesStatusText: string = 'GLES: init';
  @State filterStatusText: string = 'Filter: FSR 1.0';
  @State uiSharpnessPercent: number = Math.round(inotia4Shell.getStaticAtlasSharpness() * 100);
  @State uiSharpnessText: string = `UI CAS: ${inotia4Shell.getStaticAtlasSharpness().toFixed(2)}`;
  @State showDisclaimer: boolean = true;
  @State showInputModal: boolean = false;
  @State inputRequestId: number = 0;
  @State inputDraft: string = '';
  @State inputPlaceholder: string = '请输入内容';
  @State inputMaxLenLimit: number = UNLIMITED_INPUT_MAX_LEN;
  @State inputFieldType: InputType = InputType.Normal;
  @State showExitModal: boolean = false;
  @State exitRequestId: number = 0;
  @State exitTitle: string = '艾诺迪亚4';
  @State exitMessage: string = '是否结束游戏？';
  @State exitConfirmLabel: string = '是';
  @State exitCancelLabel: string = '否';
  private statusTimerId: number = -1;
  private disclaimerTimerId: number = -1;
  private disclaimerDismissed: boolean = false;
  private statusTickCounter: number = 0;
  private lastInputSnapshotJson: string = '';
  private lastExitSnapshotJson: string = '';
  private exitTerminating: boolean = false;
  private hudScroller: Scroller = new Scroller();

  aboutToAppear(): void {
    this.syncFilterHudState();
    this.disclaimerTimerId = setTimeout(() => {
      this.dismissDisclaimer();
    }, DISCLAIMER_DURATION_MS);
    this.statusTimerId = setInterval(() => {
      this.pollTextInputPrompt();
      this.pollExitPrompt();
      this.statusTickCounter += 1;
      if (DEBUG_HUD_ENABLED && this.showHud && this.statusTickCounter >= 8) {
        this.statusTickCounter = 0;
        this.refreshRuntimeStatus();
      }
    }, INPUT_POLL_INTERVAL_MS);
  }

  onBackPress(): boolean {
    if (this.showDisclaimer) {
      this.dismissDisclaimer();
      return true;
    }
    if (this.showExitModal) {
      this.finishExitModal(false);
      return true;
    }
    if (this.showInputModal) {
      this.finishInputModal(false);
      return true;
    }
    const pushed: boolean = inotia4Shell.pushBackKeyEvent();
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'onBackPress pushed=%{public}s', pushed ? 'true' : 'false');
    return pushed;
  }

  private hudMarginLeft(): number {
    return Math.max(16, pxToVpSafe(this.safeInsetsPx.left, this.displayDensity) + 8);
  }

  private hudMarginTop(): number {
    return Math.max(16, pxToVpSafe(this.safeInsetsPx.top, this.displayDensity) + 8);
  }

  private hudMarginRight(): number {
    return Math.max(16, pxToVpSafe(this.safeInsetsPx.right, this.displayDensity) + 8);
  }

  private dismissDisclaimer(): void {
    if (this.disclaimerTimerId !== -1) {
      clearTimeout(this.disclaimerTimerId);
      this.disclaimerTimerId = -1;
    }
    if (this.disclaimerDismissed) {
      return;
    }
    this.disclaimerDismissed = true;
    this.showDisclaimer = false;
    const hostContext = this.getUIContext().getHostContext() as common.UIAbilityContext | undefined;
    if (hostContext !== undefined) {
      hostContext.eventHub.emit(DISCLAIMER_DISMISSED_EVENT);
    }
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Disclaimer overlay closed');
  }

  aboutToDisappear(): void {
    if (this.disclaimerTimerId !== -1) {
      clearTimeout(this.disclaimerTimerId);
      this.disclaimerTimerId = -1;
    }
    if (this.statusTimerId !== -1) {
      clearInterval(this.statusTimerId);
      this.statusTimerId = -1;
    }
  }

  private handleSurfaceTouch(event: TouchEvent): void {
    if (!DEBUG_HUD_ENABLED || event.touches.length === 0) {
      return;
    }
    const primary: TouchObject = event.touches[0];
    const label: string = touchTypeToLabel(event.type);
    this.lastTouchText = formatTouchLabel(label, primary.x, primary.y);
    this.runtimeStatus = inotia4Shell.getRuntimeStatus();
    if (event.type !== TouchType.Move) {
      hilog.info(HILOG_DOMAIN, HILOG_TAG, 'ArkTS touch %{public}s', this.lastTouchText);
    }
  }

  private syncFilterHudState(): void {
    this.glesMajorVersion = inotia4Shell.getGlesMajorVersion();
    this.filterMode = inotia4Shell.getTextureFilterMode();
    this.effectiveFilterMode = inotia4Shell.getEffectiveTextureFilterMode();
    if (this.glesMajorVersion >= 3) {
      this.glesStatusText = 'GLES: ES 3.0';
    } else if (this.glesMajorVersion === 2) {
      this.glesStatusText = 'GLES: ES 2.0 (fallback)';
    } else {
      this.glesStatusText = 'GLES: pending';
    }
    const reqLabel: string = textureFilterLabel(this.filterMode);
    const effLabel: string = textureFilterLabel(this.effectiveFilterMode);
    if (this.filterMode !== this.effectiveFilterMode) {
      this.filterStatusText = `Filter: ${reqLabel} -> ${effLabel}`;
    } else {
      this.filterStatusText = `Filter: ${effLabel}`;
    }
    const sharp: number = inotia4Shell.getStaticAtlasSharpness();
    this.uiSharpnessPercent = Math.round(sharp * 100);
    this.uiSharpnessText = `UI CAS: ${(this.uiSharpnessPercent / 100).toFixed(2)}`;
  }

  private updateUiSharpness(rawPercent: number): void {
    const clampedPct: number = Math.max(0, Math.min(100, Math.round(rawPercent)));
    this.uiSharpnessPercent = clampedPct;
    const normalized: number = clampedPct / 100;
    this.uiSharpnessText = `UI CAS: ${normalized.toFixed(2)}`;
    inotia4Shell.setStaticAtlasSharpness(normalized);
  }

  private emitGameInsetConfigChanged(): void {
    const hostContext = this.getUIContext().getHostContext() as common.UIAbilityContext | undefined;
    if (hostContext !== undefined) {
      hostContext.eventHub.emit(GAME_INSET_CONFIG_CHANGED_EVENT);
    }
  }

  private selectGameInsetMode(mode: number): void {
    AppStorage.setOrCreate<number>('gameInsetMode', mode);
    this.emitGameInsetConfigChanged();
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Game safe inset preset set: %{public}s', gameInsetModeLabel(mode));
  }

  private updateGameInsetCustomPct(rawPercent: number): void {
    const clampedPct: number = clampGameInsetPercent(rawPercent);
    if (this.gameInsetMode === GAME_INSET_CUSTOM && this.gameInsetCustomPct === clampedPct) {
      return;
    }
    AppStorage.setOrCreate<number>('gameInsetCustomPct', clampedPct);
    AppStorage.setOrCreate<number>('gameInsetMode', GAME_INSET_CUSTOM);
    this.emitGameInsetConfigChanged();
  }

  private updateGameLiftPct(rawPercent: number): void {
    const clampedPct: number = clampGameLiftPercent(rawPercent);
    if (this.gameLiftPct === clampedPct) {
      return;
    }
    AppStorage.setOrCreate<number>('gameLiftPct', clampedPct);
    this.emitGameInsetConfigChanged();
  }

  private refreshRuntimeStatus(): void {
    this.runtimeStatus = inotia4Shell.getRuntimeStatus();
    this.syncFilterHudState();
  }

  private selectFilterMode(mode: number): void {
    inotia4Shell.setTextureFilterMode(mode);
    this.syncFilterHudState();
    hilog.info(HILOG_DOMAIN, HILOG_TAG,
      'Texture filter set: requested=%{public}s effective=%{public}s gles=%{public}d.0',
      textureFilterLabel(this.filterMode),
      textureFilterLabel(this.effectiveFilterMode),
      this.glesMajorVersion);
  }

  private cycleFilterMode(): void {
    const nextMode: number = (this.filterMode + 1) % 4;
    this.selectFilterMode(nextMode);
  }

  private pollTextInputPrompt(): void {
    const rawJson: string = inotia4Shell.pollTextInputRequest();
    if (rawJson === this.lastInputSnapshotJson) {
      return;
    }
    this.lastInputSnapshotJson = rawJson;
    try {
      const prompt: NativeTextInputPrompt = JSON.parse(rawJson) as NativeTextInputPrompt;
      if (prompt.active) {
        if (!this.showInputModal || this.inputRequestId !== prompt.requestId) {
          this.inputRequestId = prompt.requestId;
          this.inputDraft = prompt.initialText;
          this.inputPlaceholder = prompt.placeholder.length > 0 ? prompt.placeholder : '请输入内容';
          this.inputMaxLenLimit = prompt.maxLength > 0 ? prompt.maxLength : UNLIMITED_INPUT_MAX_LEN;
          this.inputFieldType = prompt.secure ? InputType.Password : InputType.Normal;
          this.showInputModal = true;
          hilog.info(HILOG_DOMAIN, HILOG_TAG, 'TextInput modal opened id=%{public}d kind=%{public}d',
            prompt.requestId, prompt.kind);
        }
      } else if (this.showInputModal) {
        this.showInputModal = false;
        this.inputRequestId = 0;
      }
    } catch (err) {
      hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to parse text input snapshot: %{public}s', rawJson);
    }
  }

  private finishInputModal(confirmed: boolean): void {
    const reqId: number = this.inputRequestId;
    const textValue: string = this.inputDraft;
    this.showInputModal = false;
    this.inputRequestId = 0;
    this.lastInputSnapshotJson = '';
    if (reqId > 0) {
      inotia4Shell.submitTextInputResult(reqId, confirmed, textValue);
      hilog.info(HILOG_DOMAIN, HILOG_TAG, 'TextInput submitted id=%{public}d confirmed=%{public}s',
        reqId, confirmed ? 'true' : 'false');
    }
  }

  private pollExitPrompt(): void {
    const rawJson: string = inotia4Shell.pollExitPrompt();
    if (rawJson === this.lastExitSnapshotJson) {
      return;
    }
    this.lastExitSnapshotJson = rawJson;
    try {
      const prompt: NativeExitPrompt = JSON.parse(rawJson) as NativeExitPrompt;
      if (prompt.exitRequested) {
        this.showExitModal = false;
        this.exitRequestId = 0;
        if (!this.exitTerminating) {
          this.exitTerminating = true;
          const hostContext = this.getUIContext().getHostContext() as common.UIAbilityContext | undefined;
          if (hostContext !== undefined) {
            hostContext.terminateSelf().catch(() => {
              hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to terminateSelf on exit request');
            });
          }
        }
        return;
      }
      if (prompt.active) {
        if (!this.showExitModal || this.exitRequestId !== prompt.requestId) {
          const buttons: ExitButtonPair = parseExitButtons(prompt.buttonLabels);
          this.exitRequestId = prompt.requestId;
          this.exitTitle = prompt.title.length > 0 ? prompt.title : '艾诺迪亚4';
          this.exitMessage = prompt.message.length > 0 ? prompt.message : '是否结束游戏？';
          this.exitConfirmLabel = buttons.confirmLabel;
          this.exitCancelLabel = buttons.cancelLabel;
          this.showExitModal = true;
          hilog.info(HILOG_DOMAIN, HILOG_TAG, 'ExitPrompt modal opened id=%{public}d', prompt.requestId);
        }
      } else if (this.showExitModal) {
        this.showExitModal = false;
        this.exitRequestId = 0;
      }
    } catch {
      hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to parse exit prompt snapshot: %{public}s', rawJson);
    }
  }

  private finishExitModal(confirmed: boolean): void {
    const reqId: number = this.exitRequestId;
    this.showExitModal = false;
    this.exitRequestId = 0;
    this.lastExitSnapshotJson = '';
    if (reqId > 0) {
      inotia4Shell.submitExitPromptResult(reqId, confirmed);
      hilog.info(HILOG_DOMAIN, HILOG_TAG, 'ExitPrompt submitted id=%{public}d confirmed=%{public}s',
        reqId, confirmed ? 'true' : 'false');
    }
  }

  private retryBundleStaging(): void {
    const hostContext = this.getUIContext().getHostContext() as common.UIAbilityContext | undefined;
    if (hostContext !== undefined) {
      hostContext.eventHub.emit(RETRY_STAGING_EVENT);
    }
  }

  private runLoaderProbe(): void {
    if (this.stagingUiState.phase === 'checking' || this.stagingUiState.phase === 'extracting') {
      this.probeResult = 'Resource staging is in progress; please wait until completion';
      return;
    }
    const hostContext = this.getUIContext().getHostContext() as common.UIAbilityContext | undefined;
    if (hostContext === undefined) {
      this.probeResult = 'ERROR: hostContext is undefined';
      return;
    }
    const libPath: string = `${hostContext.filesDir}/libgame.so`;
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Running loader probe with path=%{public}s', libPath);
    const result: string = inotia4Shell.probeLibgame(libPath);
    this.probeResult = result;
    inotia4Shell.configureRuntime(hostContext.filesDir, hostContext.abilityInfo.bundleName);
    this.runtimeStatus = inotia4Shell.getRuntimeStatus();
    hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Probe result: %{public}s', this.probeResult);
  }

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      XComponent({
        id: SURFACE_ID,
        type: XComponentType.SURFACE,
        libraryname: 'inotia4_shell'
      })
        .width('100%')
        .height('100%')
        .onLoad(() => {
          this.shellStatus = `XComponent loaded (${SURFACE_ID})`;
          this.refreshRuntimeStatus();
          hilog.info(HILOG_DOMAIN, HILOG_TAG, 'XComponent onLoad');
        })
        .onDestroy(() => {
          this.shellStatus = 'XComponent destroyed';
          this.refreshRuntimeStatus();
          hilog.info(HILOG_DOMAIN, HILOG_TAG, 'XComponent onDestroy');
        })
        .onTouch((event: TouchEvent) => {
          this.handleSurfaceTouch(event);
        })

      if (DEBUG_HUD_ENABLED) {
        if (this.showHud) {
          Column({ space: 6 }) {
            Row({ space: 12 }) {
              Text(`Inotia 4 (${this.nativeVersion})`)
                .fontSize(16)
                .fontWeight(FontWeight.Medium)
                .fontColor('#FFFFFF')
              Button('Hide HUD')
                .fontSize(11)
                .height(26)
                .onClick(() => {
                  this.showHud = false;
                })
            }
            .alignItems(VerticalAlign.Center)
            Scroll(this.hudScroller) {
              Column({ space: 6 }) {
                Text(this.shellStatus)
                  .fontSize(12)
                  .fontColor('#D0D5DD')
            Text(this.runtimeStatus)
              .fontSize(12)
              .fontColor('#FDE68A')
            Text(this.lastTouchText)
              .fontSize(12)
              .fontColor('#7FDBFF')
            Text(this.probeResult)
              .fontSize(11)
              .fontColor('#A6F4C5')
            Text(this.glesStatusText)
              .fontSize(12)
              .fontColor('#7FDBFF')
            Text(this.filterStatusText)
              .fontSize(12)
              .fontColor('#A6F4C5')
            Row({ space: 6 }) {
              if (this.filterMode === FILTER_LINEAR) {
                Button('Linear')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_LINEAR);
                  })
              } else {
                Button('Linear')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_LINEAR);
                  })
              }
              if (this.filterMode === FILTER_SHARP_BILINEAR) {
                Button('Sharp')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_SHARP_BILINEAR);
                  })
              } else {
                Button('Sharp')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_SHARP_BILINEAR);
                  })
              }
              if (this.filterMode === FILTER_MMPX) {
                Button('MMPX')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_MMPX);
                  })
              } else {
                Button('MMPX')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_MMPX);
                  })
              }
              if (this.filterMode === FILTER_FSR) {
                Button('FSR 1.0')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_FSR);
                  })
              } else {
                Button('FSR 1.0')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectFilterMode(FILTER_FSR);
                  })
              }
            }
            Row({ space: 8 }) {
              Text(this.uiSharpnessText)
                .fontSize(11)
                .fontColor('#D0D5DD')
                .width(78)
              Slider({
                value: this.uiSharpnessPercent,
                min: 0,
                max: 100,
                step: 1,
                style: SliderStyle.OutSet
              })
                .width(156)
                .selectedColor('#1570EF')
                .trackColor('#344054')
                .blockColor('#FFFFFF')
                .onChange((value: number, _mode: SliderChangeMode) => {
                  this.updateUiSharpness(value);
                })
              Button('0.25')
                .fontSize(10)
                .height(24)
                .backgroundColor('#344054')
                .onClick(() => {
                  this.updateUiSharpness(25);
                })
            }
            .alignItems(VerticalAlign.Center)
            Text(this.gameInsetStatusText)
              .fontSize(11)
              .fontColor('#A6F4C5')
            Row({ space: 6 }) {
              if (this.gameInsetMode === GAME_INSET_OFF) {
                Button('Off')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_OFF);
                  })
              } else {
                Button('Off')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_OFF);
                  })
              }
              if (this.gameInsetMode === GAME_INSET_16_9) {
                Button('16:9')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_16_9);
                  })
              } else {
                Button('16:9')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_16_9);
                  })
              }
              if (this.gameInsetMode === GAME_INSET_16_10) {
                Button('16:10')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_16_10);
                  })
              } else {
                Button('16:10')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_16_10);
                  })
              }
              if (this.gameInsetMode === GAME_INSET_3_2) {
                Button('3:2')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_3_2);
                  })
              } else {
                Button('3:2')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_3_2);
                  })
              }
              if (this.gameInsetMode === GAME_INSET_ARC) {
                Button('Arc')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#1570EF')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_ARC);
                  })
              } else {
                Button('Arc')
                  .fontSize(11)
                  .height(28)
                  .backgroundColor('#344054')
                  .onClick(() => {
                    this.selectGameInsetMode(GAME_INSET_ARC);
                  })
              }
            }
            Row({ space: 8 }) {
              Text(`Side: ${this.gameInsetCustomPct}%`)
                .fontSize(11)
                .fontColor('#D0D5DD')
                .width(78)
              Slider({
                value: this.gameInsetCustomPct,
                min: 0,
                max: GAME_INSET_CUSTOM_MAX_PERCENT,
                step: 1,
                style: SliderStyle.OutSet
              })
                .width(156)
                .selectedColor('#1570EF')
                .trackColor('#344054')
                .blockColor('#FFFFFF')
                .onChange((value: number, _mode: SliderChangeMode) => {
                  this.updateGameInsetCustomPct(value);
                })
            }
            .alignItems(VerticalAlign.Center)
            Row({ space: 8 }) {
              Text(`Lift: ${this.gameLiftPct}%`)
                .fontSize(11)
                .fontColor('#D0D5DD')
                .width(78)
              Slider({
                value: this.gameLiftPct,
                min: 0,
                max: GAME_LIFT_MAX_PERCENT,
                step: 1,
                style: SliderStyle.OutSet
              })
                .width(156)
                .selectedColor('#1570EF')
                .trackColor('#344054')
                .blockColor('#FFFFFF')
                .onChange((value: number, _mode: SliderChangeMode) => {
                  this.updateGameLiftPct(value);
                })
            }
            .alignItems(VerticalAlign.Center)
            Row({ space: 8 }) {
              Button('Refresh')
                .fontSize(12)
                .height(30)
                .onClick(() => {
                  this.refreshRuntimeStatus();
                })
              Button('Probe Loader')
                .fontSize(12)
                .height(30)
                .onClick(() => {
                  this.runLoaderProbe();
                })
            }
            Row({ space: 8 }) {
              Button('Next Filter')
                .fontSize(12)
                .height(30)
                .backgroundColor('#175CD3')
                .onClick(() => {
                  this.cycleFilterMode();
                })
            }
              }
              .alignItems(HorizontalAlign.Start)
            }
            .scrollBar(BarState.Auto)
            .edgeEffect(EdgeEffect.Fade)
            .constraintSize({ maxHeight: '72%' })
          }
          .padding({ left: 14, right: 14, top: 10, bottom: 10 })
          .margin({ left: this.hudMarginLeft(), top: this.hudMarginTop(), bottom: 12 })
          .constraintSize({ maxHeight: '88%' })
          .backgroundColor('#B0101828')
          .borderRadius(8)
          .alignItems(HorizontalAlign.Start)
        } else {
          Button('HUD')
            .fontSize(11)
            .height(28)
            .margin({ left: this.hudMarginLeft(), top: this.hudMarginTop() })
            .opacity(0.65)
            .onClick(() => {
              this.refreshRuntimeStatus();
              this.showHud = true;
            })
        }
      }

      if (this.showInputModal) {
        Stack({ alignContent: Alignment.Center }) {
          Column({ space: 12 }) {
            Text('文本输入')
              .fontSize(16)
              .fontWeight(FontWeight.Medium)
              .fontColor('#FFFFFF')
            TextInput({ text: $$this.inputDraft, placeholder: this.inputPlaceholder })
              .type(this.inputFieldType)
              .maxLength(this.inputMaxLenLimit)
              .defaultFocus(true)
              .fontColor('#FFFFFF')
              .placeholderColor('#98A2B3')
              .backgroundColor('#1D2939')
              .width('100%')
              .height(44)
              .borderRadius(8)
              .padding({ left: 12, right: 12 })
              .onSubmit(() => {
                this.finishInputModal(true);
              })
            Row({ space: 12 }) {
              Button('取消')
                .layoutWeight(1)
                .height(38)
                .backgroundColor('#344054')
                .onClick(() => {
                  this.finishInputModal(false);
                })
              Button('确定')
                .layoutWeight(1)
                .height(38)
                .backgroundColor('#1570EF')
                .onClick(() => {
                  this.finishInputModal(true);
                })
            }
            .width('100%')
          }
          .width('78%')
          .constraintSize({ maxWidth: 420 })
          .padding(18)
          .backgroundColor('#EE101828')
          .borderRadius(12)
          .border({ width: 1, color: '#344054' })
        }
        .width('100%')
        .height('100%')
        .backgroundColor('#80000000')
      }

      if (this.stagingUiState.phase === 'checking' ||
          this.stagingUiState.phase === 'extracting' ||
          this.stagingUiState.phase === 'error') {
        Stack({ alignContent: Alignment.Center }) {
          Column({ space: 14 }) {
            Text('艾诺迪亚4')
              .fontSize(22)
              .fontWeight(FontWeight.Bold)
              .fontColor('#FFFFFF')
            Text(this.stagingUiState.message)
              .fontSize(14)
              .fontColor('#D0D5DD')
              .textAlign(TextAlign.Center)
            if (this.stagingUiState.phase === 'extracting') {
              Progress({
                value: this.stagingUiState.completedFiles,
                total: Math.max(1, this.stagingUiState.totalFiles),
                type: ProgressType.Linear
              })
                .width('100%')
                .height(8)
                .color('#1570EF')
                .backgroundColor('#344054')
            }
            if (this.stagingUiState.phase === 'error') {
              Text(this.stagingUiState.errorDetail)
                .fontSize(12)
                .fontColor('#FDA29B')
                .textAlign(TextAlign.Center)
                .maxLines(4)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
              Button('重试')
                .width(140)
                .height(38)
                .backgroundColor('#1570EF')
                .onClick(() => {
                  this.retryBundleStaging();
                })
            }
          }
          .width('72%')
          .constraintSize({ maxWidth: 420 })
          .padding(24)
          .backgroundColor('#F0101828')
          .borderRadius(14)
          .border({ width: 1, color: '#344054' })
          .alignItems(HorizontalAlign.Center)
        }
        .width('100%')
        .height('100%')
        .backgroundColor('#101828')
      }

      if (this.showDisclaimer) {
        Stack({ alignContent: Alignment.Center }) {
          Column({ space: 14 }) {
            Text('免责与合规声明')
              .fontSize(22)
              .fontWeight(FontWeight.Bold)
              .fontColor('#111111')
            Text('本应用为非官方开源兼容性研究工程（GPL-3.0），与原发行商 Com2uS 无任何关联。')
              .fontSize(14)
              .fontColor('#222222')
              .textAlign(TextAlign.Center)
              .lineHeight(22)
            Text('相关游戏名称与商标均归原权利人所有。请确保所用游戏文件由您本人合法获取，仅限个人学习与研究使用，请勿用于商业或侵权用途。')
              .fontSize(14)
              .fontColor('#222222')
              .textAlign(TextAlign.Center)
              .lineHeight(22)
          }
          .width('78%')
          .constraintSize({ maxWidth: 560 })
          .padding({ left: 24, right: 24, top: 20, bottom: 20 })
          .alignItems(HorizontalAlign.Center)

          Stack({ alignContent: Alignment.TopEnd }) {
            Button('跳过')
              .fontSize(13)
              .fontColor('#111111')
              .backgroundColor('#F2F4F7')
              .border({ width: 1, color: '#D0D5DD' })
              .height(32)
              .padding({ left: 16, right: 16 })
              .margin({ top: this.hudMarginTop(), right: this.hudMarginRight() })
              .onClick(() => {
                this.dismissDisclaimer();
              })
          }
          .width('100%')
          .height('100%')
          .hitTestBehavior(HitTestMode.Transparent)
        }
        .width('100%')
        .height('100%')
        .backgroundColor('#FFFFFF')
      }

      if (this.showExitModal) {
        Stack({ alignContent: Alignment.Center }) {
          Column({ space: 14 }) {
            Text(this.exitTitle)
              .fontSize(17)
              .fontWeight(FontWeight.Medium)
              .fontColor('#FFFFFF')
            Text(this.exitMessage)
              .fontSize(14)
              .fontColor('#D0D5DD')
            Row({ space: 12 }) {
              Button(this.exitCancelLabel)
                .layoutWeight(1)
                .height(38)
                .backgroundColor('#344054')
                .onClick(() => {
                  this.finishExitModal(false);
                })
              Button(this.exitConfirmLabel)
                .layoutWeight(1)
                .height(38)
                .backgroundColor('#D92D20')
                .onClick(() => {
                  this.finishExitModal(true);
                })
            }
            .width('100%')
          }
          .width('76%')
          .constraintSize({ maxWidth: 380 })
          .padding(18)
          .backgroundColor('#EE101828')
          .borderRadius(12)
          .border({ width: 1, color: '#344054' })
        }
        .width('100%')
        .height('100%')
        .backgroundColor('#80000000')
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#101828')
    .expandSafeArea([SafeAreaType.SYSTEM], [SafeAreaEdge.TOP, SafeAreaEdge.BOTTOM, SafeAreaEdge.START, SafeAreaEdge.END])
  }
}
