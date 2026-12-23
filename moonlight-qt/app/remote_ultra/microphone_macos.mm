#include "brand.h"

#import <AVFoundation/AVFoundation.h>

// Why the microphone can't be opened, empty if it can. macOS itself would deliver silence instead of an error.
QString microphoneProblem()
{
    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
    case AVAuthorizationStatusAuthorized:
        return QString();
    case AVAuthorizationStatusNotDetermined:
        // Doesn't wait for the answer: the end of the stream would have to wait too
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL) {}];
        return "Allow the microphone, then turn it on again";
    default:
        return "macOS blocks the microphone. Allow it for " + Brand::value("name") + " in System Settings, Privacy & Security.";
    }
}
