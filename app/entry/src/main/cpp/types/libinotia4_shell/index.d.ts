declare namespace inotia4Shell {
  export const getShellVersion: () => string;
  export const setClearColor: (r: number, g: number, b: number, a: number) => void;
  export const probeLibgame: (filePath: string) => string;
  export const configureRuntime: (filesDir: string, packageName: string) => void;
  export const onAppForeground: () => void;
  export const onAppBackground: () => void;
  export const onAppDestroy: () => void;
  export const getRuntimeStatus: () => string;
  export const setSharpBilinearEnabled: (enabled: boolean) => void;
  export const isSharpBilinearEnabled: () => boolean;
  export const setTextureFilterMode: (mode: number) => void;
  export const getTextureFilterMode: () => number;
  export const getEffectiveTextureFilterMode: () => number;
  export const getGlesMajorVersion: () => number;
  export const setStaticAtlasSharpness: (sharpness: number) => void;
  export const getStaticAtlasSharpness: () => number;
  export const pollTextInputRequest: () => string;
  export const submitTextInputResult: (requestId: number, confirmed: boolean, text: string) => boolean;
  export const setSafeInsets: (left: number, top: number, right: number, bottom: number) => void;
  export const setPlayControlOffsets: (sideRatio: number, liftRatio: number, preset?: number) => void;
  export const pushBackKeyEvent: () => boolean;
  export const pollExitPrompt: () => string;
  export const submitExitPromptResult: (requestId: number, confirmed: boolean) => boolean;
}

export default inotia4Shell;
