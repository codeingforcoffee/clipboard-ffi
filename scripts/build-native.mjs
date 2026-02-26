/**
 * 构建原生共享库脚本
 *
 * 根据当前操作系统编译对应的 C/ObjC 源文件为共享库（.dylib / .dll / .so）。
 * 源文件位于 native/ 目录，编译产物输出到 build/ 目录下。
 *
 * 智能检测：若输出已存在且比源文件新，则跳过构建。
 *
 * 使用方式:
 *   node scripts/build-native.mjs
 *   # 或
 *   pnpm build-native
 */

import { execSync } from "node:child_process";
import path from "node:path";
import { fileURLToPath } from "node:url";
import fs from "node:fs";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const pkgRoot = path.resolve(__dirname, "..");
const nativeDir = path.join(pkgRoot, "native");
const buildDir = path.join(pkgRoot, "build");
const platform = process.platform;

/**
 * Get source and output paths for current platform
 */
function getBuildPaths() {
  switch (platform) {
    case "darwin":
      return {
        src: path.join(nativeDir, "clipboard_darwin.m"),
        out: path.join(buildDir, "libclipboard.dylib"),
      };
    case "win32":
      return {
        src: path.join(nativeDir, "clipboard_win.c"),
        out: path.join(buildDir, "clipboard.dll"),
      };
    case "linux":
      return {
        src: path.join(nativeDir, "clipboard_linux.c"),
        out: path.join(buildDir, "libclipboard.so"),
      };
    default:
      throw new Error(`[build-native] Unsupported platform: ${platform}`);
  }
}

/**
 * Check if rebuild is needed: output missing or source newer than output
 */
function needRebuild(src, out) {
  if (!fs.existsSync(out)) return true;
  if (!fs.existsSync(src)) return false; // will fail later anyway
  const srcTime = fs.statSync(src).mtimeMs;
  const outTime = fs.statSync(out).mtimeMs;
  return srcTime > outTime;
}

/**
 * Execute compile command
 */
function exec(cmd, label) {
  console.log(`\n[build-native] ${label}`);
  console.log(`  $ ${cmd}`);
  try {
    execSync(cmd, { stdio: "inherit", cwd: nativeDir });
    console.log(`  ✓ Success`);
  } catch (err) {
    console.error(`  ✗ Build failed, err: ${err}`);
    process.exit(1);
  }
}

const { src, out } = getBuildPaths();

console.log(`[build-native] Platform: ${platform}`);
console.log(`[build-native] Source directory: ${nativeDir}`);
console.log(`[build-native] Output directory: ${buildDir}`);

// 确保 build 目录存在
if (!fs.existsSync(buildDir)) {
  fs.mkdirSync(buildDir, { recursive: true });
}

if (!fs.existsSync(src)) {
  console.error(`[build-native] Source file not found: ${src}`);
  process.exit(1);
}

if (!needRebuild(src, out)) {
  console.log(`[build-native] Output is up to date, skip build (${path.basename(out)})`);
  process.exit(0);
}

/* ========== macOS ========== */
if (platform === "darwin") {
  // -dynamiclib: 生成动态链接库
  // -framework AppKit: NSPasteboard, NSImage
  // -framework Foundation: NSString, NSURL, NSArray
  // -fobjc-arc: 启用 ARC（自动引用计数）
  // -O2: 优化级别
  exec(
    `clang -dynamiclib -o "${out}" "${src}" ` +
      `-framework AppKit -framework Foundation ` +
      `-fobjc-arc -O2`,
    "Building macOS shared library (clipboard_darwin.m → libclipboard.dylib)",
  );
}

/* ========== Windows ========== */
if (platform === "win32") {
  // 尝试 MSVC (cl.exe)，如果不可用则尝试 MinGW (gcc)
  let useMsvc = false;
  let gccAvailable = false;

  try {
    execSync("cl /?", { stdio: "ignore" });
    useMsvc = true;
  } catch {
    // MSVC 不可用
  }

  if (!useMsvc) {
    // 检查 MinGW gcc 是否可用
    try {
      execSync("gcc --version", { stdio: "ignore" });
      gccAvailable = true;
    } catch {
      // gcc 也不可用
      console.log(`[build-native] Please check if gcc is installed and configured in PATH`);
    }
  }

  if (useMsvc) {
    // MSVC 编译
    // /LD: 生成 DLL
    // /utf-8: 源文件 UTF-8 编码
    // /O2: 优化
    exec(
      `cl /LD /utf-8 /O2 "${src}" /Fe:"${out}" ` +
        `user32.lib kernel32.lib gdi32.lib shell32.lib gdiplus.lib`,
      "Building Windows shared library - MSVC (clipboard_win.c → clipboard.dll)",
    );
  } else if (gccAvailable) {
    // MinGW 编译
    exec(
      `gcc -shared -O2 -o "${out}" "${src}" ` + `-lgdiplus -luser32 -lkernel32 -lgdi32 -lshell32`,
      "Building Windows shared library - MinGW (clipboard_win.c → clipboard.dll)",
    );
  } else {
    // 两个编译器都不可用
    console.error("\n[build-native] ✗ Error: No available C compiler found");
    console.error("\nPlease install one of the following tools:");
    console.error("  1. Visual Studio Build Tools (includes MSVC compiler)");
    console.error("     Download: https://visualstudio.microsoft.com/downloads/");
    console.error(
      '     Select "Build Tools for Visual Studio" and install "C++ build tools" workload',
    );
    console.error("\n  2. MinGW-w64 (includes GCC compiler)");
    console.error("     Download: https://www.mingw-w64.org/downloads/");
    console.error("     Or use MSYS2: https://www.msys2.org/");
    console.error("     After installation, ensure gcc is in PATH environment variable");
    console.error("\n  3. Install MinGW using Chocolatey:");
    console.error("     choco install mingw");
    process.exit(1);
  }
}

/* ========== Linux ========== */
if (platform === "linux") {
  // -shared: 生成共享库
  // -fPIC: 位置无关代码（共享库必须）
  // -lX11: X11 库
  // -lpthread: POSIX 线程
  exec(
    `gcc -shared -fPIC -O2 -o "${out}" "${src}" -lX11 -lpthread`,
    "Building Linux shared library (clipboard_linux.c → libclipboard.so)",
  );
}

console.log("\n[build-native] Build completed!");
