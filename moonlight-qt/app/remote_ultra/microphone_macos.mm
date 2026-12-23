#import <AVFoundation/AVFoundation.h>

// macOS gives an app that may not listen silence instead of an error
bool microphoneIsBlocked()
{
    const AVAuthorizationStatus status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    return status == AVAuthorizationStatusDenied || status == AVAuthorizationStatusRestricted;
}
