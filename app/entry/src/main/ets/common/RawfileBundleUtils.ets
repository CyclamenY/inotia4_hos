export const BUNDLE_MANIFEST_FILENAME: string = 'inotia4_bundle_manifest.json';
export const STAGED_MARKER_FILENAME: string = '.inotia4_staged_manifest.json';
export const BUNDLE_MANIFEST_SCHEMA_VERSION: number = 1;
export const STAGING_UI_STATE_KEY: string = 'stagingUiState';
export const RETRY_STAGING_EVENT: string = 'inotia4:retryStaging';

// HarmonyOS error codes used by resourceManager / fileIo.
export const ERR_RAWFILE_INVALID_PATH: number = 9001005;
export const ERR_FS_NO_ENTRY: number = 13900002;
export const ERR_FS_FILE_EXISTS: number = 13900015;

export type StagingPhase = 'idle' | 'checking' | 'extracting' | 'ready' | 'skipped' | 'error';

export interface BundleFileEntry {
  path: string;
  size: number;
  sha256: string;
}

export interface BundleManifest {
  schemaVersion: number;
  gameVersion: string;
  fingerprint: string;
  totalFiles: number;
  totalBytes: number;
  files: BundleFileEntry[];
}

export interface StagedMarker {
  schemaVersion: number;
  gameVersion: string;
  fingerprint: string;
  totalFiles: number;
  totalBytes: number;
}

export interface StagingUiState {
  phase: StagingPhase;
  message: string;
  completedFiles: number;
  totalFiles: number;
  completedBytes: number;
  totalBytes: number;
  errorDetail: string;
}

interface RawBundleFileEntryJson {
  path?: string;
  size?: number;
  sha256?: string;
}

interface RawBundleManifestJson {
  schemaVersion?: number;
  gameVersion?: string;
  fingerprint?: string;
  totalFiles?: number;
  totalBytes?: number;
  files?: RawBundleFileEntryJson[];
}

interface RawStagedMarkerJson {
  schemaVersion?: number;
  gameVersion?: string;
  fingerprint?: string;
  totalFiles?: number;
  totalBytes?: number;
}

export function createDefaultStagingUiState(): StagingUiState {
  return {
    phase: 'idle',
    message: '',
    completedFiles: 0,
    totalFiles: 0,
    completedBytes: 0,
    totalBytes: 0,
    errorDetail: ''
  };
}

export function isRawfileMissingError(code: number): boolean {
  return code === ERR_RAWFILE_INVALID_PATH;
}

export function isFileNotFoundError(code: number): boolean {
  return code === ERR_FS_NO_ENTRY;
}

export function isSafeRelativeBundlePath(relPath: string): boolean {
  if (relPath.length === 0) {
    return false;
  }
  if (relPath.startsWith('/') || relPath.endsWith('/') || relPath.includes('\\')) {
    return false;
  }
  for (let i = 0; i < relPath.length; i += 1) {
    const ch: number = relPath.charCodeAt(i);
    if (ch < 0x20 || ch === 0x7f) {
      return false;
    }
  }
  const parts: string[] = relPath.split('/');
  for (let i = 0; i < parts.length; i += 1) {
    const seg: string = parts[i];
    if (seg.length === 0 || seg === '.' || seg === '..' || seg.includes(':')) {
      return false;
    }
  }
  return true;
}

function isNonNegativeInteger(value: number | undefined): boolean {
  return typeof value === 'number' && Number.isFinite(value) && Number.isInteger(value) && value >= 0;
}

export function parseBundleManifest(rawJson: string): BundleManifest | undefined {
  if (rawJson.trim().length === 0) {
    return undefined;
  }
  let parsed: RawBundleManifestJson;
  try {
    parsed = JSON.parse(rawJson) as RawBundleManifestJson;
  } catch {
    return undefined;
  }
  if (typeof parsed !== 'object' || parsed === null) {
    return undefined;
  }
  if (parsed.schemaVersion !== BUNDLE_MANIFEST_SCHEMA_VERSION) {
    return undefined;
  }
  if (typeof parsed.fingerprint !== 'string' || parsed.fingerprint.trim().length === 0) {
    return undefined;
  }
  if (typeof parsed.gameVersion !== 'string') {
    return undefined;
  }
  if (!Array.isArray(parsed.files) || parsed.files.length === 0) {
    return undefined;
  }

  const files: BundleFileEntry[] = [];
  const seen: Set<string> = new Set<string>();
  let summedBytes: number = 0;

  for (let i = 0; i < parsed.files.length; i += 1) {
    const rawEntry: RawBundleFileEntryJson = parsed.files[i];
    if (typeof rawEntry !== 'object' || rawEntry === null) {
      return undefined;
    }
    if (typeof rawEntry.path !== 'string' || !isSafeRelativeBundlePath(rawEntry.path)) {
      return undefined;
    }
    if (seen.has(rawEntry.path)) {
      return undefined;
    }
    if (rawEntry.size === undefined || !isNonNegativeInteger(rawEntry.size)) {
      return undefined;
    }
    const sha: string = typeof rawEntry.sha256 === 'string' ? rawEntry.sha256 : '';
    seen.add(rawEntry.path);
    files.push({
      path: rawEntry.path,
      size: rawEntry.size,
      sha256: sha
    });
    summedBytes += rawEntry.size;
  }

  const totalFiles: number = isNonNegativeInteger(parsed.totalFiles)
    ? (parsed.totalFiles as number)
    : files.length;
  const totalBytes: number = isNonNegativeInteger(parsed.totalBytes)
    ? (parsed.totalBytes as number)
    : summedBytes;

  if (totalFiles !== files.length || totalBytes !== summedBytes) {
    return undefined;
  }

  return {
    schemaVersion: parsed.schemaVersion,
    gameVersion: parsed.gameVersion,
    fingerprint: parsed.fingerprint.trim(),
    totalFiles: totalFiles,
    totalBytes: totalBytes,
    files: files
  };
}

export function parseStagedMarker(rawJson: string): StagedMarker | undefined {
  if (rawJson.trim().length === 0) {
    return undefined;
  }
  let parsed: RawStagedMarkerJson;
  try {
    parsed = JSON.parse(rawJson) as RawStagedMarkerJson;
  } catch {
    return undefined;
  }
  if (typeof parsed !== 'object' || parsed === null) {
    return undefined;
  }
  if (parsed.schemaVersion !== BUNDLE_MANIFEST_SCHEMA_VERSION) {
    return undefined;
  }
  if (typeof parsed.fingerprint !== 'string' || parsed.fingerprint.trim().length === 0) {
    return undefined;
  }
  if (typeof parsed.gameVersion !== 'string') {
    return undefined;
  }
  if (!isNonNegativeInteger(parsed.totalFiles) || !isNonNegativeInteger(parsed.totalBytes)) {
    return undefined;
  }
  return {
    schemaVersion: parsed.schemaVersion,
    gameVersion: parsed.gameVersion,
    fingerprint: parsed.fingerprint.trim(),
    totalFiles: parsed.totalFiles as number,
    totalBytes: parsed.totalBytes as number
  };
}

export function buildStagedMarkerJson(manifest: BundleManifest): string {
  const marker: StagedMarker = {
    schemaVersion: manifest.schemaVersion,
    gameVersion: manifest.gameVersion,
    fingerprint: manifest.fingerprint,
    totalFiles: manifest.totalFiles,
    totalBytes: manifest.totalBytes
  };
  return JSON.stringify(marker);
}

export function shouldSkipExtraction(
  manifest: BundleManifest,
  marker: StagedMarker | undefined,
  requiredFilesValid: boolean
): boolean {
  if (marker === undefined || !requiredFilesValid) {
    return false;
  }
  return (
    marker.schemaVersion === manifest.schemaVersion &&
    marker.gameVersion === manifest.gameVersion &&
    marker.fingerprint === manifest.fingerprint &&
    marker.totalFiles === manifest.totalFiles &&
    marker.totalBytes === manifest.totalBytes
  );
}

export function selectSentinelEntries(manifest: BundleManifest): BundleFileEntry[] {
  const sentinels: BundleFileEntry[] = [];
  let hasLib: boolean = false;
  let hasAsset: boolean = false;
  let hasXml: boolean = false;

  for (let i = 0; i < manifest.files.length; i += 1) {
    const entry: BundleFileEntry = manifest.files[i];
    if (!hasLib && entry.path === 'libgame.so') {
      sentinels.push(entry);
      hasLib = true;
    } else if (!hasAsset && entry.path.startsWith('assets/')) {
      sentinels.push(entry);
      hasAsset = true;
    } else if (!hasXml && entry.path.startsWith('res/xml/')) {
      sentinels.push(entry);
      hasXml = true;
    }
    if (hasLib && hasAsset && hasXml) {
      break;
    }
  }
  return sentinels;
}

export function joinSandboxPath(baseDir: string, relPath: string): string {
  if (!isSafeRelativeBundlePath(relPath)) {
    throw new Error(`Unsafe bundle relative path: ${relPath}`);
  }
  let cleanBase: string = baseDir;
  while (cleanBase.length > 1 && cleanBase.endsWith('/')) {
    cleanBase = cleanBase.substring(0, cleanBase.length - 1);
  }
  return `${cleanBase}/${relPath}`;
}

export function getParentDirPath(filePath: string): string {
  const idx: number = filePath.lastIndexOf('/');
  if (idx <= 0) {
    return idx === 0 ? '/' : '';
  }
  return filePath.substring(0, idx);
}

export function formatBytesShort(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) {
    return '0 B';
  }
  if (bytes >= 1024 * 1024) {
    return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  }
  if (bytes >= 1024) {
    return `${(bytes / 1024).toFixed(0)} KB`;
  }
  return `${Math.round(bytes)} B`;
}

export function formatStagingProgress(
  completedFiles: number,
  totalFiles: number,
  completedBytes: number,
  totalBytes: number
): string {
  const safeTotalFiles: number = Math.max(0, Math.floor(totalFiles));
  const safeDoneFiles: number = Math.max(0, Math.min(Math.floor(completedFiles), safeTotalFiles));
  if (safeTotalFiles === 0) {
    return '正在准备游戏资源...';
  }
  if (totalBytes > 0) {
    const safeDoneBytes: number = Math.max(0, Math.min(completedBytes, totalBytes));
    return `正在准备游戏资源 (${safeDoneFiles}/${safeTotalFiles}, ${formatBytesShort(safeDoneBytes)} / ${formatBytesShort(totalBytes)})...`;
  }
  return `正在准备游戏资源 (${safeDoneFiles}/${safeTotalFiles})...`;
}
