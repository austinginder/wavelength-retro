#include <clap/clap.h>

#include "entry_impl.hpp"

extern "C" {
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#endif

CLAP_EXPORT const clap_plugin_entry clap_entry = {CLAP_VERSION_INIT, wr_entry_init, wr_entry_deinit,
                                                  wr_entry_get_factory};

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
}
