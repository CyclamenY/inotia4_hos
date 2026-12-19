import { describe, expect, it } from '@ohos/hypium';
import {
  buildStagedMarkerJson,
  BundleFileEntry,
  BundleManifest,
  ERR_RAWFILE_INVALID_PATH,
  formatBytesShort,
  formatStagingProgress,
  getParentDirPath,
  isFileNotFoundError,
  isRawfileMissingError,
  isSafeRelativeBundlePath,
  joinSandboxPath,
  parseBundleManifest,
  parseStagedMarker,
  selectSentinelEntries,
  shouldSkipExtraction,
  StagedMarker
} from '../main/ets/common/RawfileBundleUtils';

const SAMPLE_MANIFEST_JSON: string =
  '{"schemaVersion":1,"gameVersion":"1.4.2","fingerprint":"abc123def456","totalFiles":3,"totalBytes":310,"files":[' +
  '{"path":"assets/common/game_res/title.jpg","size":100,"sha256":"aaa"},' +
  '{"path":"libgame.so","size":200,"sha256":"bbb"},' +
  '{"path":"res/xml/config.xml","size":10,"sha256":"ccc"}' +
  ']}';

export default function rawfileBundleUtilsTest() {
  describe('RawfileBundleUtilsLocalTest', () => {
    it('validatesRelativeBundlePaths', 0, () => {
      expect(isSafeRelativeBundlePath('libgame.so')).assertTrue();
      expect(isSafeRelativeBundlePath('assets/common/game_res/SOUND/BGM/01.ogg')).assertTrue();
      expect(isSafeRelativeBundlePath('res/xml/config.xml')).assertTrue();

      expect(isSafeRelativeBundlePath('')).assertFalse();
      expect(isSafeRelativeBundlePath('/libgame.so')).assertFalse();
      expect(isSafeRelativeBundlePath('assets/')).assertFalse();
      expect(isSafeRelativeBundlePath('assets/../libgame.so')).assertFalse();
      expect(isSafeRelativeBundlePath('./libgame.so')).assertFalse();
      expect(isSafeRelativeBundlePath('assets\\file.jpg')).assertFalse();
      expect(isSafeRelativeBundlePath('C:/temp/a')).assertFalse();
      expect(isSafeRelativeBundlePath('assets//a.jpg')).assertFalse();
    });

    it('parsesValidManifestAndRejectsInvalidOnes', 0, () => {
      const manifest: BundleManifest | undefined = parseBundleManifest(SAMPLE_MANIFEST_JSON);
      expect(manifest !== undefined).assertTrue();
      if (manifest !== undefined) {
        expect(manifest.schemaVersion).assertEqual(1);
        expect(manifest.gameVersion).assertEqual('1.4.2');
        expect(manifest.fingerprint).assertEqual('abc123def456');
        expect(manifest.totalFiles).assertEqual(3);
        expect(manifest.totalBytes).assertEqual(310);
        expect(manifest.files.length).assertEqual(3);
      }

      expect(parseBundleManifest('')).assertUndefined();
      expect(parseBundleManifest('{broken')).assertUndefined();
      expect(parseBundleManifest(
        '{"schemaVersion":2,"gameVersion":"1.4.2","fingerprint":"x","totalFiles":1,"totalBytes":1,"files":[{"path":"libgame.so","size":1}]}'
      )).assertUndefined();
      expect(parseBundleManifest(
        '{"schemaVersion":1,"gameVersion":"1.4.2","fingerprint":"x","totalFiles":1,"totalBytes":1,"files":[{"path":"../evil.so","size":1}]}'
      )).assertUndefined();
      expect(parseBundleManifest(
        '{"schemaVersion":1,"gameVersion":"1.4.2","fingerprint":"x","totalFiles":2,"totalBytes":2,"files":[{"path":"libgame.so","size":1},{"path":"libgame.so","size":1}]}'
      )).assertUndefined();
      expect(parseBundleManifest(
        '{"schemaVersion":1,"gameVersion":"1.4.2","fingerprint":"x","totalFiles":99,"totalBytes":1,"files":[{"path":"libgame.so","size":1}]}'
      )).assertUndefined();
    });

    it('roundTripsMarkerAndChecksIdempotency', 0, () => {
      const manifest: BundleManifest | undefined = parseBundleManifest(SAMPLE_MANIFEST_JSON);
      expect(manifest !== undefined).assertTrue();
      if (manifest === undefined) {
        return;
      }

      const markerJson: string = buildStagedMarkerJson(manifest);
      const marker: StagedMarker | undefined = parseStagedMarker(markerJson);
      expect(marker !== undefined).assertTrue();

      expect(shouldSkipExtraction(manifest, marker, true)).assertTrue();
      expect(shouldSkipExtraction(manifest, undefined, true)).assertFalse();
      expect(shouldSkipExtraction(manifest, marker, false)).assertFalse();

      const changedFp: StagedMarker = {
        schemaVersion: manifest.schemaVersion,
        gameVersion: manifest.gameVersion,
        fingerprint: 'different-fp',
        totalFiles: manifest.totalFiles,
        totalBytes: manifest.totalBytes
      };
      expect(shouldSkipExtraction(manifest, changedFp, true)).assertFalse();

      const changedSize: StagedMarker = {
        schemaVersion: manifest.schemaVersion,
        gameVersion: manifest.gameVersion,
        fingerprint: manifest.fingerprint,
        totalFiles: manifest.totalFiles,
        totalBytes: manifest.totalBytes + 1
      };
      expect(shouldSkipExtraction(manifest, changedSize, true)).assertFalse();
    });

    it('selectsSentinelsAndHandlesSandboxPaths', 0, () => {
      const manifest: BundleManifest | undefined = parseBundleManifest(SAMPLE_MANIFEST_JSON);
      expect(manifest !== undefined).assertTrue();
      if (manifest === undefined) {
        return;
      }
      const sentinels: BundleFileEntry[] = selectSentinelEntries(manifest);
      expect(sentinels.length).assertEqual(3);
      expect(joinSandboxPath('/data/storage/el2/base/haps/entry/files/', 'libgame.so'))
        .assertEqual('/data/storage/el2/base/haps/entry/files/libgame.so');
      expect(getParentDirPath('/data/files/assets/common/a.jpg'))
        .assertEqual('/data/files/assets/common');
    });

    it('formatsStagingProgressAndErrorCodes', 0, () => {
      expect(formatBytesShort(0)).assertEqual('0 B');
      expect(formatBytesShort(512)).assertEqual('512 B');
      expect(formatBytesShort(2048)).assertEqual('2 KB');
      expect(formatBytesShort(5 * 1024 * 1024)).assertEqual('5.0 MB');

      const msg: string = formatStagingProgress(120, 743, 10 * 1024 * 1024, 38 * 1024 * 1024);
      expect(msg).assertEqual('正在准备游戏资源 (120/743, 10.0 MB / 38.0 MB)...');

      expect(isRawfileMissingError(ERR_RAWFILE_INVALID_PATH)).assertTrue();
      expect(isRawfileMissingError(13900002)).assertFalse();
      expect(isFileNotFoundError(13900002)).assertTrue();
    });
  });
}
