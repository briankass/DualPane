# Builds the parts of 7-Zip that DualPane uses as a library. See 7zip.sh.
include Arc_gcc.mak

LOCAL_FLAGS = $(LOCAL_FLAGS_ST)

# Only the formats DualPane opens: 7z, ZIP, RAR, TAR, CAB, GZ, BZ2, XZ, ZST.
AR_OBJS = \
  $O/Bz2Handler.o \
  $O/DeflateProps.o \
  $O/GzHandler.o \
  $O/XzHandler.o \
  $O/ZstdHandler.o \

CHM_OBJS =
ISO_OBJS =
NSIS_OBJS =
UDF_OBJS =
WIM_OBJS =

OBJS = \
  $(ARC_OBJS) \
  $O/ArchiveExports.o \

library: $O $(OBJS)
	$(CROSS_COMPILE)ar rcs $(LIBRARY) $(OBJS)

include ../../7zip_gcc.mak
