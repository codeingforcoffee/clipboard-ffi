/**
 * 剪贴板写入功能测试脚本
 *
 * 使用方式:
 *   node scripts/test-clipboard.mjs <图片文件路径>
 *
 * 示例:
 *   node scripts/test-clipboard.mjs /tmp/test.png
 *
 * 测试后可以在以下应用中验证：
 *   - 文本编辑器：Ctrl+V / Cmd+V 应粘贴图片
 *   - 文件管理器：Ctrl+V / Cmd+V 应粘贴文件
 *   - 浏览器地址栏：Ctrl+V / Cmd+V 应粘贴文件路径
 */

import { open, load, close, DataType } from "ffi-rs";
import path from "node:path";
import fs from "node:fs";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const buildDir = path.resolve(__dirname, "..", "build");

/* ========== 获取共享库路径 ========== */

function getLibPath() {
  switch (process.platform) {
    case "darwin":
      return path.join(buildDir, "libclipboard.dylib");
    case "win32":
      return path.join(buildDir, "clipboard.dll");
    case "linux":
      return path.join(buildDir, "libclipboard.so");
    default:
      throw new Error(`Unsupported platform: ${process.platform}`);
  }
}

/* ========== 错误码映射 ========== */

const ERROR_MESSAGES = {
  0: "Success",
  "-1": "Image load failed",
  "-2": "Failed to open X Display (Linux only)",
  "-3": "Failed to acquire clipboard ownership (Linux only)",
  "-4": "Failed to open clipboard (Windows only)",
  "-5": "Invalid parameters (empty path or file does not exist)",
};

/* ========== 主测试逻辑 ========== */

function main() {
  const args = process.argv.slice(2);

  if (args.length === 0) {
    console.log("Usage: node scripts/test-clipboard.mjs <image-file-path>");
    console.log("Example: node scripts/test-clipboard.mjs /tmp/test.png");
    process.exit(1);
  }

  const filePath = path.resolve(args[0]);

  if (!fs.existsSync(filePath)) {
    console.error(`Error: File not found - ${filePath}`);
    process.exit(1);
  }

  const libPath = getLibPath();
  if (!fs.existsSync(libPath)) {
    console.error(`Error: Native library not found - ${libPath}`);
    console.error("Please run: pnpm build-native");
    process.exit(1);
  }

  console.log(`Platform: ${process.platform}`);
  console.log(`Native library: ${libPath}`);
  console.log(`Image file: ${filePath}`);
  console.log(`File size: ${(fs.statSync(filePath).size / 1024).toFixed(1)} KB`);
  console.log("---");

  // 1. Open shared library
  console.log("1. Opening native shared library...");
  open({
    library: "clipboard",
    path: libPath,
  });

  // 2. Call writeImageFile
  console.log("2. Calling writeImageFile...");
  const result = load({
    library: "clipboard",
    funcName: "writeImageFile",
    retType: DataType.I32,
    paramsType: [DataType.String],
    paramsValue: [filePath],
  });

  const errorMsg = ERROR_MESSAGES[String(result)] || `Unknown error (code: ${result})`;
  console.log(`3. Return value: ${result} (${errorMsg})`);

  if (result === 0) {
    console.log("---");
    console.log("✓ Write successful! Now try:");
    console.log("  - Paste in image editor → should show image");
    console.log("  - Paste in file manager → should show file");
    console.log("  - Paste in text editor → should show file path");
  } else {
    console.error(`✗ Write failed: ${errorMsg}`);
  }

  // 3. Close shared library
  // Note: On Linux, clipboard thread may still be running, data will be unavailable after close
  // In actual usage, should only close before application exit
  if (process.platform !== "linux") {
    close("clipboard");
  } else {
    console.log(
      "\nNote: Clipboard thread is still running on Linux, waiting 10 seconds before exit...",
    );
    console.log("     Please test paste functionality within 10 seconds.");
    setTimeout(() => {
      close("clipboard");
      process.exit(0);
    }, 10000);
  }
}

main();
