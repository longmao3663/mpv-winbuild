/* Only used by the experimental Android projection. */
#include "../android-pq-output/pq_diagnostic.h"
static _Thread_local PqwDiagnostic pq_trace;

static void g8_pqd(enum PqdStage stage) { pqd_at(&pq_trace,stage); }

/* Record exactly which known ABI requirements are advertised, without
 * exporting arbitrary vendor strings or passing unsupported extensions. */
static VkResult pqd_extensions(VkPhysicalDevice gpu,const char *const *want,size_t n,int64_t *mask)
{
    uint32_t count=0;
    VkResult rc=gpu ? vkEnumerateDeviceExtensionProperties(gpu,NULL,&count,NULL)
                    : vkEnumerateInstanceExtensionProperties(NULL,&count,NULL);
    if (rc!=VK_SUCCESS) return rc;
    if (!count) { *mask=0; return VK_SUCCESS; }
    if (count>4096 || n>16) return VK_ERROR_INITIALIZATION_FAILED;
    VkExtensionProperties *ext=calloc(count,sizeof *ext);
    if (!ext) return VK_ERROR_OUT_OF_HOST_MEMORY;
    rc=gpu ? vkEnumerateDeviceExtensionProperties(gpu,NULL,&count,ext)
           : vkEnumerateInstanceExtensionProperties(NULL,&count,ext);
    if (rc==VK_SUCCESS) {
        *mask=0;
        for (size_t i=0;i<n;++i)
            for (uint32_t j=0;j<count;++j)
                if (!strcmp(want[i],ext[j].extensionName)) *mask|=INT64_C(1)<<i;
    }
    free(ext);
    return rc;
}
