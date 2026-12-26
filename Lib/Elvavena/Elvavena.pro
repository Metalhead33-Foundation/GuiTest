TEMPLATE = lib
TARGET = Elvavena
CONFIG += shared c++2a
CONFIG -= qt

DEFINES += MH_UTIL_EXPORT

INCLUDEPATH += $$PWD/..

SOURCES += \
    Io/ElvDataSerializationSchema.cpp \
    Io/ElvIoDeviceProxy.cpp \
    Io/ElvVersionedArchive.cpp \
    Io/ElvPackageManifest.cpp \
    Io/ElvPackageLinker.cpp \
    Net/ElvNetReplicationSchema.cpp \
    Net/ElvNetReplicationPolicy.cpp \
    Util/Runtime/ElvCrashReport.cpp \
    Util/Runtime/ElvLogging.cpp \
    Util/Runtime/ElvLaunchOptions.cpp \
    Util/Runtime/ElvProfiler.cpp \
    Util/Runtime/ElvSettings.cpp \
    Input/ElvInputMapping.cpp \
    Net/ElvNetSession.cpp \
    Net/ElvHttp.cpp \
    Util/Core/ElvDynamicLib.cpp \
    Util/Concurrency/ElvEventLoop.cpp \
    Util/Math/ElvFrustum.cpp \
    Util/Concurrency/ElvJobGraph.cpp \
    Util/Concurrency/ElvPollingEventLoop.cpp \
    Util/Core/ElvRng.cpp \
    Util/Concurrency/ElvThreadPool.cpp \
    Util/Serialization/ElvUuid.cpp \
    Util/Serialization/r128.c

HEADERS += \
    Io/ElvAsyncCompletion.hpp \
    Io/ElvBitStream.hpp \
    Io/ElvDataSerializationSchema.hpp \
    Io/ElvDataStream.hpp \
    Io/ElvStreamBuffer.hpp \
    Io/ElvEventLoopWakeup.hpp \
    Io/ElvEventPoller.hpp \
    Io/ElvIoAsync.hpp \
    Io/ElvIoDevice.hpp \
    Io/ElvIoDeviceProxy.hpp \
    Io/ElvVersionedArchive.hpp \
    Io/ElvPackageManifest.hpp \
    Io/ElvPackageLinker.hpp \
    Io/ElvIoSystem.hpp \
    Net/ElvDatagramTransport.hpp \
    Net/ElvLoopbackTransport.hpp \
    Net/ElvHttp.hpp \
    Net/ElvNetClockSync.hpp \
    Net/ElvNetCongestion.hpp \
    Net/ElvNetFieldDelta.hpp \
    Net/ElvNetFragment.hpp \
    Net/ElvNetId.hpp \
    Net/ElvNetInterpolation.hpp \
    Net/ElvNetInterest.hpp \
    Net/ElvNetLockstep.hpp \
    Net/ElvNetNatTraversal.hpp \
    Net/ElvNetPrediction.hpp \
    Net/ElvNetProtocol.hpp \
    Net/ElvNetReplicationPipeline.hpp \
    Net/ElvNetReplicationRegistry.hpp \
    Net/ElvNetReplicationSchema.hpp \
    Net/ElvNetRpc.hpp \
    Net/ElvNetSecurity.hpp \
    Net/ElvNetReplicationPolicy.hpp \
    Util/Runtime/ElvCrashReport.hpp \
    Util/Runtime/ElvLogging.hpp \
    Util/Runtime/ElvLaunchOptions.hpp \
    Util/Runtime/ElvProfiler.hpp \
    Util/Runtime/ElvSettings.hpp \
    Input/ElvInputMapping.hpp \
    Net/ElvNetSequence.hpp \
    Net/ElvNetSnapshot.hpp \
    Net/ElvNetSession.hpp \
    Net/ElvNetTypes.hpp \
    Util/Memory/ElvAlexandrescuResource.hpp \
    Util/Memory/ElvAllocatorBasic.hpp \
    Util/Concurrency/ElvAsyncExecutor.hpp \
    Util/Containers/ElvBinaryTree.hpp \
    Util/Memory/ElvBitmapAllocator.hpp \
    Util/Serialization/ElvChecksum.hpp \
    Util/Containers/ElvChunkyArray.hpp \
    Util/Concurrency/ElvCommandQueue.hpp \
    Util/Containers/ElvContainerBasic.hpp \
    Util/Containers/ElvContiguousRingBuffer.hpp \
    Util/Containers/ElvContinuousIterator.hpp \
    Util/Core/ElvDeferStack.hpp \
    Util/Math/ElvDither.hpp \
    Util/Math/ElvBlueNoise.hpp \
    Util/Containers/ElvDoubleBufferedVector.hpp \
    Util/Core/ElvDynamicLib.hpp \
    Util/Math/ElvEdgeFunction.hpp \
    Util/Serialization/ElvEndianness.hpp \
    Util/Concurrency/ElvEventLoop.hpp \
    Util/Concurrency/ElvPollingEventLoop.hpp \
    Util/Core/ElvException.hpp \
    Util/Core/ElvStringUtil.hpp \
    Util/Math/ElvFixedPoint.hpp \
    Util/Math/ElvFixedPointStr.hpp \
    Util/Math/ElvFixedPointMath.hpp \
    Util/Math/ElvBounds.hpp \
    Util/Math/ElvBvh.hpp \
    Util/Math/ElvRay.hpp \
    Util/Containers/ElvFixedStack.hpp \
    Util/Math/ElvFrustum.hpp \
    Util/Memory/ElvFreelist.hpp \
    Util/Math/ElvFuzzy.hpp \
    Util/Memory/ElvHeapArray.hpp \
    Util/Containers/ElvIdPool.hpp \
    Util/Containers/ElvIntegralIterator.hpp \
    Util/Math/ElvInterpolation.hpp \
    Util/Memory/ElvIntrusiveArray.hpp \
    Util/Concurrency/ElvJobGraph.hpp \
    Util/Math/ElvLuminance.hpp \
    Util/Math/ElvMathUtil.hpp \
    Util/Math/ElvNormDenorm.hpp \
    Util/Core/ElvObserv.hpp \
    Util/Containers/ElvRingBuffer.hpp \
    Util/Core/ElvRng.hpp \
    Util/Core/ElvScopeGuard.hpp \
    Util/Serialization/ElvSnowflake.hpp \
    Util/Containers/ElvSpanHelpers.hpp \
    Util/Memory/ElvStackAllocator.hpp \
    Util/Containers/ElvStringhashMap.hpp \
    Util/Concurrency/ElvThreadPool.hpp \
    Util/Containers/ElvThreadsafeContainer.hpp \
    Util/Containers/ElvThreadsafeQueue.hpp \
    Util/Core/ElvUtilGlobals.hpp \
    Util/Serialization/ElvUuid.hpp \
    Util/Math/half.hpp

DISTFILES += \
    Elvavena.pri \
    README.md
