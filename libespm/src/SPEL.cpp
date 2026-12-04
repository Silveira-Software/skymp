#include "libespm/SPEL.h"
#include "libespm/ReadUnaligned.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

SPEL::Data SPEL::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "SPIT", 4)) {
        result.spellItem = reinterpret_cast<const SPITData*>(data);
      } else if (!std::memcmp(type, "EFID", 4)) {
        result.effects.emplace_back(
          Effect{ ReadFieldScalar<uint32_t>(data, dataSize), nullptr });
      } else if (!std::memcmp(type, "EFIT", 4)) {
        result.effects.back().effectItem = reinterpret_cast<const EFIT*>(data);
      } else if (!std::memcmp(type, "CTDA", 4) && !result.effects.empty()) {
        result.effects.back().hasConditions = true;
      }
    },
    compressedFieldsCache);
  return result;
}

}
