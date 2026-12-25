// Videos on macOS, with the encoder every Mac has.
#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>

#include <algorithm>

#include "../platform/platform.h"
#include "../render/device.h"
#include "json.h"
#include "video.h"

namespace qv {
bool canMakeVideo() { return true; }

static CGImageRef load(const std::string& path) {
  NSURL* url = [NSURL fileURLWithPath:@(path.c_str())];
  CGImageSourceRef s = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
  CGImageRef i = s ? CGImageSourceCreateImageAtIndex(s, 0, nullptr) : nullptr;
  if (s) CFRelease(s);
  return i;
}

// One picture after another into an MP4 file.
void makeVideo(const VideoJob& job) {
  @autoreleasepool {
    CGImageRef first = load(job.pictures.front());
    if (!first) throw Error("Can't read " + job.pictures.front());
    const size_t w = CGImageGetWidth(first) + CGImageGetWidth(first) % 2, h = CGImageGetHeight(first) + CGImageGetHeight(first) % 2;
    CGImageRelease(first);
    const std::string part = job.output + ".part.mp4";
    removeFile(part);
    NSError* error = nil;
    AVAssetWriter* writer = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithPath:@(part.c_str())] fileType:AVFileTypeMPEG4 error:&error];
    if (!writer) throw Error("Can't write " + job.output);
    writer.shouldOptimizeForNetworkUse = YES;
    const bool large = w > 4096 || h > 2304;  // more than H.264 may hold
    const double bits = double(w) * double(h) * job.fps * 0.22 * std::clamp(job.quality, 0.05, 1.0) * (large ? 0.6 : 1.0);
    NSString* transfer = AVVideoTransferFunction_ITU_R_709_2;
    if (@available(macOS 15.0, *)) transfer = AVVideoTransferFunction_IEC_sRGB;  // what the pictures are
    NSDictionary* settings = @{
      AVVideoCodecKey : large ? AVVideoCodecTypeHEVC : AVVideoCodecTypeH264,
      AVVideoWidthKey : @(w),
      AVVideoHeightKey : @(h),
      AVVideoColorPropertiesKey : @{AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2, AVVideoTransferFunctionKey : transfer, AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2},
      AVVideoCompressionPropertiesKey : @{AVVideoAverageBitRateKey : @(std::max(bits, 1e6)), AVVideoExpectedSourceFrameRateKey : @(job.fps)}
    };
    AVAssetWriterInput* input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
    input.expectsMediaDataInRealTime = NO;
    AVAssetWriterInputPixelBufferAdaptor* adaptor = [AVAssetWriterInputPixelBufferAdaptor
        assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input
                                   sourcePixelBufferAttributes:@{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA), (id)kCVPixelBufferWidthKey : @(w), (id)kCVPixelBufferHeightKey : @(h)}];
    if (![writer canAddInput:input]) throw Error("This Mac can't make a video of " + std::to_string(w) + " x " + std::to_string(h) + " pixels.");
    [writer addInput:input];
    if (![writer startWriting]) throw Error(std::string("The video couldn't be started. ") + (writer.error.localizedDescription.UTF8String ?: ""));
    [writer startSessionAtSourceTime:kCMTimeZero];
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    std::string bad;
    const int32_t scale = 90000;
    for (size_t i = 0; i < job.pictures.size() && bad.empty(); i++) {
      @autoreleasepool {
        while (!input.readyForMoreMediaData && writer.status == AVAssetWriterStatusWriting) [NSThread sleepForTimeInterval:0.002];
        CGImageRef img = load(job.pictures[i]);
        CVPixelBufferRef buffer = nullptr;
        if (!img) bad = "Can't read " + job.pictures[i];
        else if (CVPixelBufferPoolCreatePixelBuffer(nullptr, adaptor.pixelBufferPool, &buffer) != kCVReturnSuccess) bad = "Not enough memory for the video.";
        else {
          CVPixelBufferLockBaseAddress(buffer, 0);
          CGContextRef c = CGBitmapContextCreate(CVPixelBufferGetBaseAddress(buffer), w, h, 8, CVPixelBufferGetBytesPerRow(buffer), space, uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Little));
          CGContextSetRGBFillColor(c, 0, 0, 0, 1);
          CGContextFillRect(c, CGRectMake(0, 0, w, h));
          CGContextDrawImage(c, CGRectMake(0, h - CGImageGetHeight(img), CGImageGetWidth(img), CGImageGetHeight(img)), img);
          CGContextRelease(c);
          CVPixelBufferUnlockBaseAddress(buffer, 0);
          if (![adaptor appendPixelBuffer:buffer withPresentationTime:CMTimeMake(int64_t(double(i) * scale / job.fps + 0.5), scale)]) bad = std::string("The video couldn't be written. ") + (writer.error.localizedDescription.UTF8String ?: "");
        }
        if (buffer) CVPixelBufferRelease(buffer);
        if (img) CGImageRelease(img);
        if (job.progress && bad.empty()) job.progress(int(i + 1));
      }
    }
    CGColorSpaceRelease(space);
    if (bad.empty()) {
      [input markAsFinished];
      [writer endSessionAtSourceTime:CMTimeMake(int64_t(double(job.pictures.size()) * scale / job.fps + 0.5), scale)];
      dispatch_semaphore_t done = dispatch_semaphore_create(0);
      [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
      dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
      if (writer.status != AVAssetWriterStatusCompleted) bad = std::string("The video couldn't be finished. ") + (writer.error.localizedDescription.UTF8String ?: "");
    } else {
      [writer cancelWriting];
    }
    if (!bad.empty()) {
      removeFile(part);
      throw Error(bad);
    }
    if (!replaceFile(part, job.output)) throw Error("Can't write " + job.output);
  }
}
}  // namespace qv
