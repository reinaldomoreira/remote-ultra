#include "brand.h"
#include "streamtext.h"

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
        return StreamText::tr("Allow the microphone, then turn it on again");
    default:
        return StreamText::tr("macOS blocks the microphone. Allow it for %1 in System Settings, Privacy & Security.").arg(Brand::value("name"));
    }
}
