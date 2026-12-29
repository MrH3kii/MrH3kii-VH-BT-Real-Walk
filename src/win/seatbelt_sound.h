#pragma once
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
namespace vhbt::audio {
inline void play_seatbelt(bool fasten) {
  static const auto sounds = [] {
    auto make = [](bool closing) {
      constexpr unsigned rate=22050; const unsigned count=closing?2600u:3000u;
      std::vector<std::uint8_t> w(44u+count*2u,0);
      auto p16=[&](size_t a,uint16_t v){w[a]=v&255;w[a+1]=v>>8;};
      auto p32=[&](size_t a,uint32_t v){for(int j=0;j<4;++j)w[a+j]=(v>>(8*j))&255;};
      std::memcpy(w.data(),"RIFF",4);p32(4,36+count*2);std::memcpy(w.data()+8,"WAVEfmt ",8);
      p32(16,16);p16(20,1);p16(22,1);p32(24,rate);p32(28,rate*2);p16(32,2);p16(34,16);
      std::memcpy(w.data()+36,"data",4);p32(40,count*2);
      uint32_t seed=closing?0xA341316Cu:0xC8013EA4u;
      for(unsigned i=0;i<count;++i){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
        double t=double(i)/rate,env=std::exp(-t*(closing?58.0:49.0));
        double n=(int(seed&65535u)-32768)/32768.0;
        double tone=std::sin(6.283185307179586*(closing?1450.0:1120.0)*t);
        double v=(n*.52+tone*.48)*env*(i<180?1.0:.32);
        int16_t sample=static_cast<int16_t>(std::clamp(v,-1.0,1.0)*19000);
        p16(44+i*2,static_cast<uint16_t>(sample));
      } return w;
    }; return std::pair{make(true),make(false)};
  }();
  const auto& w=fasten?sounds.first:sounds.second;
  PlaySoundA(reinterpret_cast<LPCSTR>(w.data()),nullptr,SND_ASYNC|SND_MEMORY|SND_NODEFAULT);
}
}
