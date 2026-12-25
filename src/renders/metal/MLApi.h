#ifndef BIRD_ML_API_H
#define BIRD_ML_API_H

/**
 * The one include through which the backend sees Metal. Only Objective-C++
 * can read it, so everything the rest of the engine includes (MLBackend.h)
 * stays plain C++.
 */
#ifndef __OBJC__
#error "Metal backend headers need Objective-C++; include MLBackend.h instead."
#endif

// Before Objective-C turns `nil`, one of its functions, into a keyword.
#include "../../serialization/UUID.h"

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#endif	// BIRD_ML_API_H
