/**
 * macOS 剪贴板原生实现
 *
 * 使用 NSPasteboard API 同时写入图片数据和文件路径（URI）到系统剪贴板。
 * 写入后剪贴板将同时包含：
 *   - 图片数据（TIFF/PNG 格式，可直接粘贴到支持图片的应用）
 *   - 文件路径（public.file-url / NSFilenamesPboardType，可粘贴到文件管理器等）
 *
 * 编译命令：
 *   clang -dynamiclib -o libclipboard.dylib native/clipboard_darwin.m \
 *     -framework AppKit -framework Foundation -fobjc-arc
 */

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

/**
 * writeImageFile - 将图片文件同时以图片格式和文件路径格式写入剪贴板
 *
 * @param filepath  图片文件的绝对路径（UTF-8 编码）
 * @return 0 成功, -1 图片加载失败, -2 文件路径无效
 */
int writeImageFile(const char* filepath) {
    @autoreleasepool {
        if (!filepath) return -2;

        NSString *path = [NSString stringWithUTF8String:filepath];
        if (!path || path.length == 0) return -2;

        // 检查文件是否存在
        if (![[NSFileManager defaultManager] fileExistsAtPath:path]) {
            return -2;
        }

        // 从文件加载图片
        NSImage *image = [[NSImage alloc] initWithContentsOfFile:path];
        if (!image) return -1;

        // 创建文件 URL
        NSURL *fileURL = [NSURL fileURLWithPath:path];

        // 获取系统剪贴板并清空
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        [pasteboard clearContents];

        /**
         * writeObjects: 方法会自动根据每个对象的类型注册对应的剪贴板格式：
         *
         * NSURL (fileURL) 注册:
         *   - public.file-url (kUTTypeFileURL)
         *   - public.url (kUTTypeURL)
         *   - NSFilenamesPboardType (旧版兼容)
         *
         * NSImage 注册:
         *   - public.tiff (kUTTypeTIFF)
         *   - public.png (kUTTypePNG)
         *
         * 这样剪贴板将同时包含图片和文件路径数据，
         * 粘贴时目标应用会根据自己支持的类型选择最合适的。
         */
        BOOL success = [pasteboard writeObjects:@[fileURL, image]];

        return success ? 0 : -1;
    }
}
