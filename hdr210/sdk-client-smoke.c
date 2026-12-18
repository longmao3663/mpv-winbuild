/* Minimal external consumer for the installed SDK, not part of either package. */
#include <stdio.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>

int main(void)
{
    mpv_handle *mpv = mpv_create();
    if (!mpv)
        return 1;
    if (mpv_client_api_version() != MPV_CLIENT_API_VERSION ||
        mpv_set_option_string(mpv, "config", "no") < 0 ||
        mpv_set_option_string(mpv, "load-scripts", "no") < 0 ||
        mpv_set_option_string(mpv, "vo", "null") < 0 ||
        mpv_set_option_string(mpv, "ao", "null") < 0 ||
        mpv_set_option_string(mpv, "vf", "madvr-hdr210") < 0 ||
        mpv_initialize(mpv) < 0) {
        mpv_terminate_destroy(mpv);
        return 2;
    }
    char *version = mpv_get_property_string(mpv, "mpv-version");
    if (!version) {
        mpv_terminate_destroy(mpv);
        return 3;
    }
    puts(version);
    mpv_free(version);
    mpv_terminate_destroy(mpv);
    return 0;
}
