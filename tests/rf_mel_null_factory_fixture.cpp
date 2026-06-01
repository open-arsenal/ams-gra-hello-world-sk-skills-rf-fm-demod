#include <rfmel/admin/AdminMEL.h>
#include <rfmel/data/DataMEL.h>

#include <memory>
#include <string_view>

extern "C" std::shared_ptr<ams::iface::rfmel::AdminMEL>
createAdminMEL(std::string_view) {
  return nullptr;
}

extern "C" std::shared_ptr<ams::iface::rfmel::DataMEL>
createDataMEL(std::string_view) {
  return nullptr;
}
