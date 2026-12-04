# Copyright (c) 2026 Huawei Technologies Co., Ltd.
# This program is free software, you can redistribute it and/or modify it under the terms and conditions of
# CANN Open Software License Agreement Version 2.0 (the "License").
# Please refer to the License for details. You may not use this file except in compliance with the License.
# THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
# INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
# See LICENSE in the root of the software repository for the full text of the License.

"""Build independently compiled ASC modules and a shared-buffer paired runner.

Supports reviewed maximum, sigmoid, swi_glu and small-plane grid R7 adapters.
"""

from pathlib import Path
import argparse
import hashlib
import json
import re
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
OPERATORS = {"maximum": 2, "sigmoid": 1, "swi_glu": 1, "grid_sampler_3d": 2}


def digest(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def validate_build_recipe(source, operator):
    path = Path(source) / "CMakeLists.txt"
    if not path.exists():
        return  # Explicit kernel/tiling payloads use the recipe below.
    text = path.read_text()
    for line in (
        f'target_include_directories({operator} PRIVATE "$ENV{{APROF_SKILL_LIB}}/skills/ascendc-aprof-profiling/assets")',
        f"target_link_libraries({operator} PRIVATE msprofiler)",
    ):
        text = text.replace(line, "")
    expected = f"""cmake_minimum_required(VERSION 3.16)
find_package(ASC REQUIRED)
project({operator}_direct LANGUAGES ASC CXX)
set(CMAKE_CXX_STANDARD 17)
add_executable({operator} op_host/{operator}.asc)
target_include_directories({operator} PRIVATE op_host op_kernel)
target_link_libraries({operator} PRIVATE tiling_api register platform unified_dlog dl m graph_base ascendcl ascendc_runtime)
target_link_directories({operator} PRIVATE "$ENV{{ASCEND_HOME_PATH}}/lib64" "$ENV{{ASCEND_HOME_PATH}}/aarch64-linux/lib64")
target_compile_options({operator} PRIVATE $<$<COMPILE_LANGUAGE:ASC>:--npu-arch=dav-2201>)
"""

    def normalize(s):
        return " ".join(re.sub(r"^\s*#[^\n]*$", "", s, flags=re.M).split())

    if normalize(text) != normalize(expected):
        raise ValueError(
            "source build recipe changed; flags/includes/architecture require an adapter review"
        )


COMMON = r"""
#include "module_api.h"
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
static std::string Arg(int argc,char **argv,const std::string &name){
 if(argc%2!=1)throw std::invalid_argument("expected option pairs");std::map<std::string,std::string> args;
 for(int i=1;i+1<argc;i+=2)if(!args.emplace(argv[i],argv[i+1]).second)throw std::invalid_argument("duplicate option");return args.at(name);
}
static std::vector<uint64_t> Shape(const std::string &text){
 if(text.empty()||text.back()==',')throw std::invalid_argument("shape");
 std::vector<uint64_t> values;std::stringstream in(text);std::string word;
 while(std::getline(in,word,',')){size_t pos=0;auto value=std::stoull(word,&pos);if(!value||pos!=word.size()||word[0]=='-')throw std::invalid_argument("shape");values.push_back(value);}return values;
}
static size_t Bytes(const std::vector<uint64_t> &shape,size_t item){
 if(shape.empty())throw std::invalid_argument("empty shape");size_t n=item;
 for(auto d:shape){if(!d||d>SIZE_MAX/n)throw std::invalid_argument("shape overflow");n*=d;}return n;
}
static thread_local std::string error_text;
template<class F>static int Guard(F f){try{f();return 0;}catch(const std::exception &e){error_text=e.what();return 1;}}
struct State { @TILING_TYPE@ tiling;PairMetadata info;int64_t cores; };
static const char *names[]={@NAMES@};
static int Prepare(int argc,char **argv,int64_t cores,void **state){return Guard([&]{
 auto s=std::make_unique<State>();s->cores=cores;
 const auto dtype_text=Arg(argc,argv,"--dtype");uint32_t dtype=0;size_t item=0;
 @DTYPE@
 @INPUTS@
 @PARAMS@
 s->tiling=@COMPUTE@;const auto &t=s->tiling;
 @WORKSPACE@
 s->info={@INPUT_COUNT@,{n0,n1},t.@OUTPUT@*item,sizeof(t),workspace,&s->tiling,sizeof(names)/sizeof(names[0]),names};
 *state=s.release();
});}
static const PairMetadata *Metadata(void *state){return &static_cast<State*>(state)->info;}
static int Launch(void *state,void *stream,void *x0,void *x1,void *y,void *parameters,void *workspace){return Guard([&]{
 auto *s=static_cast<State*>(state);const auto &t=s->tiling;
 @LAUNCH@
});}
static void Destroy(void *state){delete static_cast<State*>(state);}
static const char *Error(){return error_text.c_str();}
extern "C" __attribute__((visibility("default"))) const PairModuleAPI *pair_get_api(){
 static const PairModuleAPI api={2,Prepare,Metadata,Launch,Destroy,Error};return &api;
}
"""


def generate(operator, role, kernel):
    entries = re.findall(r'extern "C"[^\n]*\bvoid\s+(\w+)\s*\(', kernel)
    assert entries and len(entries) == len(set(entries))
    prefix = "".join(f"#define {name} pair_{role}_{name}\n" for name in entries)
    prefix += f'#include "{operator}_tiling.h"\n#include "{operator}_kernel.asc"\n'
    kernel_name = f"pair_{role}_{operator}_kernel"
    call = f"{kernel_name}<<<t.blockNum,nullptr,stream>>>((uint8_t*)x0,(uint8_t*)x1,(uint8_t*)y,(uint8_t*)parameters"
    if operator == "maximum":
        replacements = {
            "TILING_TYPE": "MaximumTilingData",
            "SHAPE0": "x1-shape",
            "SHAPE1": "x2-shape",
            "PARAMS": "",
            "COMPUTE": "ComputeMaximumTiling(s0,s1,dtype,cores)",
            "OUTPUT": "totalLength",
            "WORKSPACE": "size_t workspace=0;",
            "NAMES": json.dumps(kernel_name),
            "LAUNCH": call + ");",
            "DTYPE": 'if(dtype_text=="float16"){dtype=MAX_FLOAT16;item=2;}else if(dtype_text=="float32"){dtype=MAX_FLOAT32;item=4;}else if(dtype_text=="bfloat16"){dtype=MAX_BFLOAT16;item=2;}else if(dtype_text=="int8"){dtype=MAX_INT8;item=1;}else if(dtype_text=="int32"){dtype=MAX_INT32;item=4;}else if(dtype_text=="int64"){dtype=MAX_INT64;item=8;}else throw std::invalid_argument("dtype");',
        }
    elif operator in ("sigmoid", "swi_glu"):
        unary_call = f"{kernel_name}<<<t.blockNum,nullptr,stream>>>((uint8_t*)x0,(uint8_t*)y,(uint8_t*)parameters);"
        dtype_prefix = "SIGMOID" if operator == "sigmoid" else "SWIGLU"
        replacements = {
            "TILING_TYPE": "SigmoidTilingData"
            if operator == "sigmoid"
            else "SwiGluTilingData",
            "INPUTS": 'const auto s0=Shape(Arg(argc,argv,"--numel"));if(s0.size()!=1)throw std::invalid_argument("numel must be a positive integer");const size_t n0=Bytes(s0,item),n1=0;'
            if operator == "sigmoid"
            else 'const auto s0=Shape(Arg(argc,argv,"--shape"));const size_t n0=Bytes(s0,item),n1=0;',
            "PARAMS": "",
            "COMPUTE": "ComputeSigmoidTiling(n0/item,dtype,cores)",
            "OUTPUT": "totalLength",
            "WORKSPACE": "size_t workspace=0;",
            "NAMES": json.dumps(kernel_name),
            "LAUNCH": unary_call,
            "DTYPE": f'if(dtype_text=="float16"){{dtype={dtype_prefix}_FLOAT16;item=2;}}else if(dtype_text=="float32"){{dtype={dtype_prefix}_FLOAT32;item=4;}}else if(dtype_text=="bfloat16"){{dtype={dtype_prefix}_BFLOAT16;item=2;}}else throw std::invalid_argument("dtype");',
        }
        if operator == "swi_glu":
            replacements.update(
                PARAMS=r"""const auto dim_text=Arg(argc,argv,"--dim");size_t dim_pos=0;int64_t dim=std::stoll(dim_text,&dim_pos);
 if(dim_pos!=dim_text.size())throw std::invalid_argument("invalid dim");
 if(dim<0)dim+=static_cast<int64_t>(s0.size());
 if(dim<0||dim>=static_cast<int64_t>(s0.size()))throw std::invalid_argument("dim out of range");
 if(s0[dim]%2)throw std::invalid_argument("split dimension must be even");
 uint64_t segment=s0[dim]/2;for(size_t i=dim+1;i<s0.size();++i)segment*=s0[i];""",
                COMPUTE="ComputeSwiGluTiling(n0/item/2,segment,dtype,cores)",
                OUTPUT="outputLength",
            )
    elif operator == "grid_sampler_3d":
        geometry = f"pair_{role}_grid_sampler_3d_geometry"
        replacements = {
            "TILING_TYPE": "GridSampler3DTilingData",
            "SHAPE0": "x-shape",
            "SHAPE1": "grid-shape",
            "COMPUTE": "ComputeGridSampler3DTiling(s0,s1,dtype,interp,padding,align,cores)",
            "OUTPUT": "outputNumel",
            "PARAMS": r"""const auto mode=Arg(argc,argv,"--interpolation"),pad=Arg(argc,argv,"--padding"),corner=Arg(argc,argv,"--align-corners");
 if(mode!="bilinear"&&mode!="nearest")throw std::invalid_argument("interpolation");
 if(pad!="zeros"&&pad!="border"&&pad!="reflection")throw std::invalid_argument("padding");
 if(corner!="0"&&corner!="1")throw std::invalid_argument("align-corners");
 uint32_t interp=mode=="bilinear"?GRID_BILINEAR:GRID_NEAREST,padding=pad=="zeros"?GRID_ZEROS:(pad=="border"?GRID_BORDER:GRID_REFLECTION);bool align=corner=="1";""",
            "WORKSPACE": 'if(t.d*t.h*t.w*item>131072)throw std::invalid_argument("adapter supports R7 small input planes <=128KiB only");size_t workspace=t.geometryLength*(interp==GRID_NEAREST?1:14)*sizeof(uint32_t);',
            "NAMES": json.dumps(geometry) + "," + json.dumps(kernel_name),
            "LAUNCH": f"{geometry}<<<static_cast<uint32_t>(s->cores),nullptr,stream>>>((uint8_t*)x1,(uint8_t*)workspace,(uint8_t*)parameters);\n"
            + call
            + ",(uint8_t*)workspace);",
            "DTYPE": 'if(dtype_text=="float16"){dtype=GRID_FP16;item=2;}else if(dtype_text=="float32"){dtype=GRID_FP32;item=4;}else throw std::invalid_argument("dtype");',
        }
    else:
        raise ValueError(operator)
    replacements["INPUT_COUNT"] = str(OPERATORS[operator])
    if "INPUTS" not in replacements:
        replacements["INPUTS"] = (
            f'const auto s0=Shape(Arg(argc,argv,"--{replacements["SHAPE0"]}")),s1=Shape(Arg(argc,argv,"--{replacements["SHAPE1"]}"));const size_t n0=Bytes(s0,item),n1=Bytes(s1,item);'
        )
    body = COMMON
    for key, value in replacements.items():
        body = body.replace("@" + key + "@", value)
    assert "@" not in body
    return prefix + body, entries


def build(operator, source_a, source_b, output, replicas=8, jobs=2):
    if operator not in OPERATORS or not 2 <= replicas <= 32 or not 1 <= jobs <= 32:
        raise ValueError("invalid build configuration")
    for source in (source_a, source_b):
        validate_build_recipe(source, operator)
    hosts = [Path(s) / "op_host" / f"{operator}.asc" for s in (source_a, source_b)]
    if any(p.exists() for p in hosts) and (
        not all(p.is_file() for p in hosts)
        or hosts[0].read_bytes() != hosts[1].read_bytes()
    ):
        raise ValueError(
            "host dispatch differs; this adapter supports kernel/tiling changes only"
        )
    out = Path(output).resolve()
    out.mkdir()
    for name in [
        "module_api.h",
        "runner.asc",
        "paired_task.h",
        "device_shared_timing.h",
        "device_task_profile.h",
    ]:
        shutil.copy2(HERE / name, out / name)
    manifest = {
        "operator": operator,
        "replicas": replicas,
        "roles": [],
        "module_api_version": 2,
        "input_count": OPERATORS[operator],
        "adapter": operator + "-single-kernel"
        if operator != "grid_sampler_3d"
        else "grid-r7-small-plane",
        "scope": "Read-only one/two-input operators; reviewed launch ABI. Host dispatch/build changes require an adapter review.",
        "build_policy": "Independent ASC modules, dav-2201, original kernel/tiling includes; RTLD_LOCAL/Bsymbolic; entry renaming only.",
    }
    for i, source in enumerate([Path(source_a).resolve(), Path(source_b).resolve()]):
        dst = out / f"source_{i}"
        shutil.copytree(source / "op_kernel", dst)
        context = out / f"source_context_{i}"
        context.mkdir()
        if (source / "CMakeLists.txt").is_file():
            shutil.copy2(source / "CMakeLists.txt", context / "CMakeLists.txt")
        if (source / "op_host").is_dir():
            shutil.copytree(source / "op_host", context / "op_host")
        source_files = {
            "op_kernel/" + p.relative_to(dst).as_posix(): digest(p)
            for p in dst.rglob("*")
            if p.is_file()
        }
        source_files.update(
            {
                p.relative_to(context).as_posix(): digest(p)
                for p in context.rglob("*")
                if p.is_file()
            }
        )
        code, entries = generate(
            operator, i, (dst / f"{operator}_kernel.asc").read_text()
        )
        if operator != "grid_sampler_3d" and entries != [operator + "_kernel"]:
            raise ValueError(operator + " adapter requires a single complete kernel")
        if operator == "grid_sampler_3d" and not {
            "grid_sampler_3d_kernel",
            "grid_sampler_3d_geometry",
        } <= set(entries):
            raise ValueError("grid R7 pipeline is missing")
        adapter = out / f"role_{i}.asc"
        adapter.write_text(code)
        manifest["roles"].append(
            {
                "source": str(source),
                "source_files": dict(sorted(source_files.items())),
                "kernel_sha256": digest(dst / f"{operator}_kernel.asc"),
                "tiling_sha256": digest(dst / f"{operator}_tiling.h"),
                "adapter_sha256": digest(adapter),
                "binary": str(out / f"build/librole_{i}.so"),
            }
        )
    cmake = """cmake_minimum_required(VERSION 3.16)
find_package(ASC REQUIRED)
project(paired LANGUAGES ASC CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_executable(paired runner.asc)
"""
    for i in range(2):
        cmake += f'add_library(role_{i} SHARED role_{i}.asc)\ntarget_include_directories(role_{i} PRIVATE source_{i})\ntarget_link_options(role_{i} PRIVATE "-Wl,-Bsymbolic")\n'
    for target in ["paired", "role_0", "role_1"]:
        cmake += f"""target_link_libraries({target} PRIVATE tiling_api register platform unified_dlog dl m graph_base ascendcl ascendc_runtime msprofiler)
target_link_directories({target} PRIVATE "$ENV{{ASCEND_HOME_PATH}}/lib64" "$ENV{{ASCEND_HOME_PATH}}/aarch64-linux/lib64")
target_compile_options({target} PRIVATE $<$<COMPILE_LANGUAGE:ASC>:--npu-arch=dav-2201>)
"""
    (out / "CMakeLists.txt").write_text(cmake)
    with (out / "build.log").open("w") as log:
        subprocess.run(
            ["cmake", "-S", str(out), "-B", str(out / "build")],
            stdout=log,
            stderr=subprocess.STDOUT,
            check=True,
        )
        subprocess.run(
            ["cmake", "--build", str(out / "build"), "-j", str(jobs)],
            stdout=log,
            stderr=subprocess.STDOUT,
            check=True,
        )
    for role in manifest["roles"]:
        role["binary_sha256"] = digest(role["binary"])
        role["copies"] = []
        for copy in range(replicas):
            path = Path(role["binary"] + ".copy" + str(copy))
            shutil.copy2(role["binary"], path)
            role["copies"].append({"path": str(path), "sha256": digest(path)})
    manifest["binary"] = str(out / "build/paired")
    manifest["binary_sha256"] = digest(manifest["binary"])
    files = [
        p
        for p in out.rglob("*")
        if p.is_file()
        and ("build" not in p.relative_to(out).parts)
        and p.name not in ("build.log", "build-manifest.json")
    ]
    manifest["bindings"] = [
        {"path": str(p), "sha256": digest(p)} for p in sorted(files)
    ]
    manifest["bindings"] += [
        {"path": manifest["binary"], "sha256": manifest["binary_sha256"]}
    ] + [copy for role in manifest["roles"] for copy in role["copies"]]
    (out / "build-manifest.json").write_text(json.dumps(manifest, indent=2))
    print(out / "build-manifest.json")
    return manifest


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument(
        "--adapter",
        choices=["maximum", "sigmoid", "swi_glu", "grid-r7-small-plane", "tensors-v3"],
        required=True,
    )
    p.add_argument("--task", help="frozen benchmark task, required for tensors-v3")
    p.add_argument("--source-a", required=True)
    p.add_argument("--source-b", required=True)
    p.add_argument("--output-dir", required=True)
    p.add_argument("--replicas", type=int, default=8)
    p.add_argument("--jobs", type=int, default=2)
    a = p.parse_args()
    if a.adapter == "tensors-v3":
        import sys

        sys.path.insert(0, str(HERE.parents[1]))
        from benchmark.execution import build as build_v3

        if not a.task or a.replicas != 8:
            p.error("tensors-v3 requires --task and eight replicas")
        build_v3(a.source_a, a.source_b, a.task, a.output_dir, a.jobs)
    else:
        build(
            "grid_sampler_3d" if a.adapter == "grid-r7-small-plane" else a.adapter,
            a.source_a,
            a.source_b,
            a.output_dir,
            a.replicas,
            a.jobs,
        )
