import localUnitTest from './LocalUnit.test';
import rawfileBundleUtilsTest from './RawfileBundleUtils.test';

export default function testsuite() {
  localUnitTest();
  rawfileBundleUtilsTest();
}
