// Single source of the mod's version (used by main.cpp and the version resource).
#pragma once
#define NFS13HR_VER_MAJOR 1
#define NFS13HR_VER_MINOR 0
#define NFS13HR_VER_PATCH 0
#define NFS13HR_STR2(x) #x
#define NFS13HR_STR(x) NFS13HR_STR2(x)
#define NFS13HR_VERSION NFS13HR_STR(NFS13HR_VER_MAJOR) "." NFS13HR_STR(NFS13HR_VER_MINOR) "." NFS13HR_STR(NFS13HR_VER_PATCH)
