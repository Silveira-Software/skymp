#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class ARMO final : public RecordHeader
{
public:
  static constexpr auto kType = "ARMO";

  struct Data
  {
    uint32_t baseRatingX100 = 0;
    uint32_t baseValue = 0;
    float weight = 0;
    uint32_t enchantmentFormId = 0;
    uint32_t equipSlotId = 0; // only for shields

    struct
    {
      bool present = false;
      uint32_t bodyPartFlags = 0;
      uint32_t skill = 0;
    } bodt, bod2;

    // SRP perks (04/12/2026): armor type from BOD2 (offset 4) or BODT
    // (offset 8): 0 light, 1 heavy, 2 clothing; kNoArmorType when absent.
    static constexpr uint32_t kNoArmorType = 0xffffffff;
    uint32_t armorType = kNoArmorType;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};

static_assert(sizeof(ARMO) == sizeof(RecordHeader));

}

#pragma pack(pop)
