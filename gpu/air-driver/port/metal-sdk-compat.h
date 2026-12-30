/*
 * metal-sdk-compat.h: two Metal declarations that SDKs before iOS 26 do not have, and K90's Metal driver uses.
 *
 * K90 compiles its driver against the iOS 26 SDK (userland/compile_targets.py: Xcode's, or its
 * xnu-deps/26/sdk/iPhoneOS.sdk). Compiled against the iPhoneOS 16.5 SDK -- the one darwin/userland/env.sh builds
 * our arm64e code with -- the driver fails on exactly two things, and on nothing else:
 *
 *   annibalemetal_device_caps.inc:191   MTLPipelineOptionBindingInfo (new in the 26 SDK: the name that
 *                                       MTLPipelineOptionArgumentInfo took; 1 << 0, where 1 << 1 is
 *                                       MTLPipelineOptionBufferTypeInfo and 1 << 2 FailOnBinaryArchiveMiss)
 *   annibalemetal_residency.inc:27      -[MTLResidencySetDescriptor initialCapacity], whose class is iOS 18's
 *                                       (the 16.5 SDK has no MTLResidencySet at all, so the lookup finds
 *                                       another method of that name, returning id)
 *
 * Both are copied word for word from Metal.framework/Headers of the iPhoneOS SDK: MTLDevice.h and
 * MTLResidencySet.h, the same in iPhoneOS26.0.sdk and in iPhoneOS27.2.sdk. With an SDK that has them (18 for the
 * class, 26 for the name) nothing here is compiled, and the driver is K90's as K90 builds it.
 *
 * Not K90's file: the port's. darwin/userland/metal-air.sh includes it first, and only when the SDK lacks the class.
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#if !defined(__IPHONE_18_0)
NS_ASSUME_NONNULL_BEGIN

API_AVAILABLE(macos(15.0), ios(18.0))
@interface MTLResidencySetDescriptor : NSObject<NSCopying>
@property (nullable, copy, nonatomic) NSString *label;
@property (nonatomic) NSUInteger initialCapacity;
@end

NS_ASSUME_NONNULL_END
#endif

#if !defined(__IPHONE_26_0)
enum {
	MTLPipelineOptionBindingInfo = 1 << 0,
};
#endif
