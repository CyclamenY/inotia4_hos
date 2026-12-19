import { common } from '@kit.AbilityKit';
import { util } from '@kit.ArkTS';
import { BusinessError } from '@kit.BasicServicesKit';
import { fileIo } from '@kit.CoreFileKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import {
  buildStagedMarkerJson,
  BUNDLE_MANIFEST_FILENAME,
  BundleFileEntry,
  BundleManifest,
  ERR_FS_FILE_EXISTS,
  formatStagingProgress,
  getParentDirPath,
  isFileNotFoundError,
  isRawfileMissingError,
  joinSandboxPath,
  parseBundleManifest,
  parseStagedMarker,
  selectSentinelEntries,
  shouldSkipExtraction,
  STAGED_MARKER_FILENAME,
  StagedMarker,
  STAGING_UI_STATE_KEY,
  StagingUiState
} from './RawfileBundleUtils';

const HILOG_DOMAIN: number = 0x0000;
const HILOG_TAG: string = 'Inotia4Stage';
const PROGRESS_FILE_INTERVAL: number = 8;
const PROGRESS_TIME_INTERVAL_MS: number = 50;
const YIELD_FILE_INTERVAL: number = 12;
const LARGE_FILE_YIELD_BYTES: number = 512 * 1024;

export type StagingResultStatus =
  | 'skipped_no_manifest'
  | 'skipped_up_to_date'
  | 'extracted'
  | 'cancelled'
  | 'error';

export interface StagingResult {
  status: StagingResultStatus;
  message: string;
}

function publishUiState(state: StagingUiState): void {
  AppStorage.setOrCreate<StagingUiState>(STAGING_UI_STATE_KEY, state);
}

function yieldEventLoop(): Promise<void> {
  return new Promise<void>((resolve) => {
    setTimeout(() => {
      resolve();
    }, 0);
  });
}

function errorCodeOf(err: Object): number {
  const bizErr = err as BusinessError;
  return typeof bizErr.code === 'number' ? bizErr.code : -1;
}

function errorMessageOf(err: Object): string {
  const bizErr = err as BusinessError;
  if (typeof bizErr.message === 'string' && bizErr.message.length > 0) {
    return `${bizErr.code}: ${bizErr.message}`;
  }
  return `${err}`;
}

async function ensureDirCached(dirPath: string, createdDirs: Set<string>): Promise<void> {
  if (dirPath.length === 0 || createdDirs.has(dirPath)) {
    return;
  }
  try {
    await fileIo.mkdir(dirPath, true);
  } catch (err) {
    const code: number = errorCodeOf(err as Object);
    if (code !== ERR_FS_FILE_EXISTS) {
      throw err as Error;
    }
  }
  createdDirs.add(dirPath);
}

async function writeBytesAtomically(destPath: string, bytes: Uint8Array): Promise<void> {
  const tmpPath: string = `${destPath}.tmp`;
  const file = await fileIo.open(
    tmpPath,
    fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
  );
  try {
    const buffer: ArrayBuffer = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
    if (buffer.byteLength > 0) {
      let writtenTotal: number = 0;
      while (writtenTotal < buffer.byteLength) {
        const chunk: ArrayBuffer = writtenTotal === 0 ? buffer : buffer.slice(writtenTotal);
        const written: number = await fileIo.write(file.fd, chunk);
        if (written <= 0) {
          throw new Error(`Short write to ${tmpPath}`);
        }
        writtenTotal += written;
      }
    }
  } catch (err) {
    await fileIo.close(file).catch(() => {});
    await fileIo.unlink(tmpPath).catch(() => {});
    throw err as Error;
  }
  await fileIo.close(file);
  await fileIo.rename(tmpPath, destPath);
}

async function writeTextAtomically(destPath: string, text: string): Promise<void> {
  const encoder: util.TextEncoder = util.TextEncoder.create('utf-8');
  const bytes: Uint8Array = encoder.encodeInto(text);
  await writeBytesAtomically(destPath, bytes);
}

async function readMarkerIfPresent(markerPath: string): Promise<StagedMarker | undefined> {
  try {
    const content: string = await fileIo.readText(markerPath);
    return parseStagedMarker(content);
  } catch (err) {
    const code: number = errorCodeOf(err as Object);
    if (!isFileNotFoundError(code)) {
      hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Failed to read staging marker: %{public}s',
        errorMessageOf(err as Object));
    }
    return undefined;
  }
}

async function verifySentinelFiles(filesDir: string, manifest: BundleManifest): Promise<boolean> {
  const sentinels: BundleFileEntry[] = selectSentinelEntries(manifest);
  for (let i = 0; i < sentinels.length; i += 1) {
    const entry: BundleFileEntry = sentinels[i];
    const targetPath: string = joinSandboxPath(filesDir, entry.path);
    try {
      const st = await fileIo.stat(targetPath);
      if (st.size !== entry.size) {
        hilog.info(HILOG_DOMAIN, HILOG_TAG,
          'Sentinel size mismatch for %{public}s: actual=%{public}d expected=%{public}d',
          entry.path, st.size, entry.size);
        return false;
      }
    } catch {
      hilog.info(HILOG_DOMAIN, HILOG_TAG, 'Sentinel missing: %{public}s', entry.path);
      return false;
    }
  }
  return true;
}

export async function ensureRawfileBundleStaged(
  context: common.UIAbilityContext,
  isCancelled: () => boolean
): Promise<StagingResult> {
  const startMs: number = Date.now();
  const filesDir: string = context.filesDir;
  const markerPath: string = joinSandboxPath(filesDir, STAGED_MARKER_FILENAME);

  let manifestBytes: Uint8Array;
  try {
    manifestBytes = await context.resourceManager.getRawFileContent(BUNDLE_MANIFEST_FILENAME);
  } catch (err) {
    const code: number = errorCodeOf(err as Object);
    if (isRawfileMissingError(code)) {
      hilog.info(HILOG_DOMAIN, HILOG_TAG,
        'No rawfile manifest (%{public}s); skipping auto-staging (dev/hdc-push mode)',
        BUNDLE_MANIFEST_FILENAME);
      publishUiState({
        phase: 'skipped',
        message: '',
        completedFiles: 0,
        totalFiles: 0,
        completedBytes: 0,
        totalBytes: 0,
        errorDetail: ''
      });
      return { status: 'skipped_no_manifest', message: 'No rawfile manifest present' };
    }
    const detail: string = errorMessageOf(err as Object);
    hilog.error(HILOG_DOMAIN, HILOG_TAG, 'Failed to read rawfile manifest: %{public}s', detail);
    publishUiState({
      phase: 'error',
      message: '读取资源清单失败',
      completedFiles: 0,
      totalFiles: 0,
      completedBytes: 0,
      totalBytes: 0,
      errorDetail: detail
    });
    return { status: 'error', message: detail };
  }

  if (isCancelled()) {
    return { status: 'cancelled', message: 'Cancelled before manifest parse' };
  }

  const decoder: util.TextDecoder = util.TextDecoder.create('utf-8');
  const manifestText: string = decoder.decodeToString(manifestBytes);
  const manifest: BundleManifest | undefined = parseBundleManifest(manifestText);
  if (manifest === undefined) {
    const detail: string = `Invalid manifest JSON in rawfile/${BUNDLE_MANIFEST_FILENAME}`;
    hilog.error(HILOG_DOMAIN, HILOG_TAG, '%{public}s', detail);
    publishUiState({
      phase: 'error',
      message: '资源清单格式无效',
      completedFiles: 0,
      totalFiles: 0,
      completedBytes: 0,
      totalBytes: 0,
      errorDetail: detail
    });
    return { status: 'error', message: detail };
  }

  publishUiState({
    phase: 'checking',
    message: '正在检查游戏资源...',
    completedFiles: 0,
    totalFiles: manifest.totalFiles,
    completedBytes: 0,
    totalBytes: manifest.totalBytes,
    errorDetail: ''
  });

  const existingMarker: StagedMarker | undefined = await readMarkerIfPresent(markerPath);
  if (existingMarker !== undefined) {
    const sentinelsOk: boolean = await verifySentinelFiles(filesDir, manifest);
    if (shouldSkipExtraction(manifest, existingMarker, sentinelsOk)) {
      const elapsedMs: number = Date.now() - startMs;
      hilog.info(HILOG_DOMAIN, HILOG_TAG,
        'Rawfile bundle up-to-date (fingerprint=%{public}s..., files=%{public}d, skip=%{public}dms)',
        manifest.fingerprint.substring(0, 12), manifest.totalFiles, elapsedMs);
      publishUiState({
        phase: 'ready',
        message: '',
        completedFiles: manifest.totalFiles,
        totalFiles: manifest.totalFiles,
        completedBytes: manifest.totalBytes,
        totalBytes: manifest.totalBytes,
        errorDetail: ''
      });
      return { status: 'skipped_up_to_date', message: `Up-to-date in ${elapsedMs}ms` };
    }
  }

  hilog.info(HILOG_DOMAIN, HILOG_TAG,
    'Starting async rawfile extraction: files=%{public}d bytes=%{public}d version=%{public}s',
    manifest.totalFiles, manifest.totalBytes, manifest.gameVersion);

  // Clear previous completion marker so an interrupted extraction replays next launch.
  await fileIo.unlink(markerPath).catch(() => {});

  const createdDirs: Set<string> = new Set<string>();
  let completedFiles: number = 0;
  let completedBytes: number = 0;
  let lastProgressMs: number = 0;

  publishUiState({
    phase: 'extracting',
    message: formatStagingProgress(0, manifest.totalFiles, 0, manifest.totalBytes),
    completedFiles: 0,
    totalFiles: manifest.totalFiles,
    completedBytes: 0,
    totalBytes: manifest.totalBytes,
    errorDetail: ''
  });

  try {
    for (let i = 0; i < manifest.files.length; i += 1) {
      if (isCancelled()) {
        hilog.warn(HILOG_DOMAIN, HILOG_TAG, 'Rawfile extraction cancelled at %{public}d/%{public}d',
          completedFiles, manifest.totalFiles);
        return { status: 'cancelled', message: 'Cancelled during extraction' };
      }

      const entry: BundleFileEntry = manifest.files[i];
      const destPath: string = joinSandboxPath(filesDir, entry.path);
      const parentDir: string = getParentDirPath(destPath);
      await ensureDirCached(parentDir, createdDirs);

      const bytes: Uint8Array = await context.resourceManager.getRawFileContent(entry.path);
      if (bytes.byteLength !== entry.size) {
        throw new Error(
          `Size mismatch for ${entry.path}: rawfile=${bytes.byteLength} manifest=${entry.size}`
        );
      }

      await writeBytesAtomically(destPath, bytes);
      completedFiles += 1;
      completedBytes += entry.size;

      const nowMs: number = Date.now();
      const shouldUpdateUi: boolean =
        completedFiles === 1 ||
        completedFiles === manifest.totalFiles ||
        completedFiles % PROGRESS_FILE_INTERVAL === 0 ||
        nowMs - lastProgressMs >= PROGRESS_TIME_INTERVAL_MS;
      if (shouldUpdateUi) {
        lastProgressMs = nowMs;
        publishUiState({
          phase: 'extracting',
          message: formatStagingProgress(
            completedFiles,
            manifest.totalFiles,
            completedBytes,
            manifest.totalBytes
          ),
          completedFiles: completedFiles,
          totalFiles: manifest.totalFiles,
          completedBytes: completedBytes,
          totalBytes: manifest.totalBytes,
          errorDetail: ''
        });
      }

      if (completedFiles % YIELD_FILE_INTERVAL === 0 || entry.size >= LARGE_FILE_YIELD_BYTES) {
        await yieldEventLoop();
      }
    }

    await writeTextAtomically(markerPath, buildStagedMarkerJson(manifest));
    const elapsedMs: number = Date.now() - startMs;
    hilog.info(HILOG_DOMAIN, HILOG_TAG,
      'Completed async rawfile extraction: files=%{public}d bytes=%{public}d elapsed=%{public}dms',
      completedFiles, completedBytes, elapsedMs);
    publishUiState({
      phase: 'ready',
      message: '',
      completedFiles: manifest.totalFiles,
      totalFiles: manifest.totalFiles,
      completedBytes: manifest.totalBytes,
      totalBytes: manifest.totalBytes,
      errorDetail: ''
    });
    return { status: 'extracted', message: `Extracted ${completedFiles} files in ${elapsedMs}ms` };
  } catch (err) {
    const detail: string = errorMessageOf(err as Object);
    hilog.error(HILOG_DOMAIN, HILOG_TAG,
      'Rawfile extraction failed at %{public}d/%{public}d: %{public}s',
      completedFiles, manifest.totalFiles, detail);
    publishUiState({
      phase: 'error',
      message: '游戏资源释放失败',
      completedFiles: completedFiles,
      totalFiles: manifest.totalFiles,
      completedBytes: completedBytes,
      totalBytes: manifest.totalBytes,
      errorDetail: detail
    });
    return { status: 'error', message: detail };
  }
}
