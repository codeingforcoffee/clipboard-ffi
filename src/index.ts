import { open, load, close, DataType } from "ffi-rs";
import path from "node:path";
import fs from "node:fs";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";

const resolvePackage =
  typeof (globalThis as typeof globalThis & { require?: NodeRequire }).require !== "undefined"
    ? (id: string) =>
        (globalThis as typeof globalThis & { require: NodeRequire }).require.resolve(id)
    : createRequire(import.meta.url).resolve;

/* ========== 库名与路径常量 ========== */

const LIBRARY_KEY = "ffi_clipboard";
const PACKAGE_NAME = "@coffeeFish/clipboard-ffi";

/**
 * 解析原生库路径：始终基于本包根目录，便于被 Electron 等打包场景正确加载。
 *
 * Electron 打包时，原生动态库会被 asarUnpack 解压到 app.asar.unpacked/，
 * dlopen 无法加载 asar 内二进制，需将 app.asar 替换为 app.asar.unpacked。
 */
function getNativeLibraryPath(): string {
  let buildDir: string;
  try {
    const pkgJson = resolvePackage(`${PACKAGE_NAME}/package.json`);
    buildDir = path.join(path.dirname(pkgJson), "build");
  } catch {
    const currentDir =
      typeof __dirname !== "undefined"
        ? __dirname
        : path.dirname(fileURLToPath(import.meta.url));
    buildDir = path.resolve(currentDir, "..", "build");
  }
  let libPath: string;
  switch (process.platform) {
    case "darwin":
      libPath = path.join(buildDir, "libclipboard.dylib");
      break;
    case "win32":
      libPath = path.join(buildDir, "clipboard.dll");
      break;
    case "linux":
      libPath = path.join(buildDir, "libclipboard.so");
      break;
    default:
      throw new Error(`[${PACKAGE_NAME}] Unsupported operating system: ${process.platform}`);
  }
  // Electron 打包后，原生库在 app.asar.unpacked，需将 app.asar 替换为 app.asar.unpacked（dlopen 无法加载 asar 内二进制）
  libPath = libPath.replace(/app\.asar(?!\.unpacked)/, "app.asar.unpacked");
  return libPath;
}

/* ========== 初始化状态管理 ========== */

let initialized = false;

/**
 * 初始化 ffi-rs 并打开原生共享库
 *
 * 只需要调用一次。如果尚未初始化，writeImageFile 内部会自动调用。
 */
export function initClipboardLibrary(): void {
  if (initialized) return;

  const libPath = getNativeLibraryPath();

  if (!fs.existsSync(libPath)) {
    throw new Error(
      `[${PACKAGE_NAME}] Native library not found: ${libPath}\n` +
        `Please run 'pnpm build' to compile the native library first.`,
    );
  }

  open({
    library: LIBRARY_KEY,
    path: libPath,
  });

  initialized = true;
}

/**
 * 释放原生库资源
 *
 * 通常不需要手动调用，进程退出时会自动释放。
 */
export function disposeClipboardLibrary(): void {
  if (!initialized) return;

  close(LIBRARY_KEY);
  initialized = false;
}

/* ========== 核心 API ========== */

/**
 * 错误码含义
 */
export const ClipboardErrorCode = {
  SUCCESS: 0,
  IMAGE_LOAD_FAILED: -1,
  DISPLAY_OPEN_FAILED: -2, // Linux: Failed to open X Display
  CLIPBOARD_ACQUIRE_FAILED: -3, // Linux: Failed to acquire clipboard ownership
  CLIPBOARD_OPEN_FAILED: -4, // Windows: Failed to open clipboard
  INVALID_PARAMS: -5, // Invalid parameters (empty path or file does not exist)
} as const;

export type ClipboardErrorCode = (typeof ClipboardErrorCode)[keyof typeof ClipboardErrorCode];

/**
 * writeImageFile - 将图片文件同时以图片格式和文件路径格式写入系统剪贴板
 *
 * 调用后剪贴板将同时包含：
 *   - 图片数据（可以粘贴为图片）
 *   - 文件路径 / text/uri-list（可以粘贴为文件）
 *
 * @param filePath - 图片文件的绝对路径
 *                   macOS/Windows: 支持 PNG/JPEG/BMP/GIF/TIFF 等常见格式
 *                   Linux: 建议使用 PNG 格式（直接传递原始字节作为 image/png）
 *
 * @returns 错误码，0 表示成功，负数表示失败（参见 ClipboardErrorCode）
 *
 * @example
 * ```ts
 * import { writeImageFile } from '@coffeeFish/clipboard-ffi';
 *
 * const result = writeImageFile('/Users/test/photo.png');
 * if (result === 0) {
 *   console.log('Successfully written to clipboard! You can now paste as image or file.');
 * }
 * ```
 */
export function writeImageFile(filePath: string): number {
  if (!filePath) {
    return ClipboardErrorCode.INVALID_PARAMS;
  }

  // 确保库已初始化
  initClipboardLibrary();

  const result = load({
    library: LIBRARY_KEY,
    funcName: "writeImageFile",
    retType: DataType.I32,
    paramsType: [DataType.String],
    paramsValue: [filePath],
  });

  return result as number;
}

/* ========== 默认导出 ========== */

export default {
  writeImageFile,
  initClipboardLibrary,
  disposeClipboardLibrary,
  ClipboardErrorCode,
};
