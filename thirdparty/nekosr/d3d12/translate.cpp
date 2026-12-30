#include "spirv_hlsl.hpp"
#include <fstream>
#include <iostream>
int main(int argc,char** argv) try {
 if(argc!=3)return 1;
 std::ifstream f(argv[1],std::ios::binary|std::ios::ate);if(!f)return 2;
 std::vector<uint32_t> v(size_t(f.tellg())/4);f.seekg(0);f.read((char*)v.data(),v.size()*4);
 spirv_cross::CompilerHLSL h(std::move(v));
 spirv_cross::CompilerHLSL::Options opts{};opts.shader_model=60;
 h.set_hlsl_options(opts);
 std::ofstream o(argv[2]);o<<h.compile();return o?0:3;
}catch(const std::exception& e){std::cerr<<e.what();return 4;}
