"""Emit typed Win64 Vulkan call adapters from the matching local Khronos registry.

Pointers in guest structs are VA-sized integers. Copy each graph into a temporary
arena, translating only fields identified by the registry. No guest allocators.
"""
from pathlib import Path
from imports64 import SYMBOLS
import xml.etree.ElementTree as etree

SPECIAL = {'vkMapMemory', 'vkUnmapMemory', 'vkEnumerateDeviceExtensionProperties',
           'vkEnumerateInstanceExtensionProperties'}
COMMANDS = (set(SYMBOLS['vulkan-1']) - SPECIAL) | {
    'vkCmdBindPipeline','vkCmdPushConstants','vkCmdDrawIndexedIndirect',
    'vkCmdPushDescriptorSetKHR','vkEnumerateInstanceVersion',
    'vkGetPhysicalDeviceFeatures2','vkGetPhysicalDeviceProperties2'}


def children(node, tag):
    return [x for x in node.findall(tag) if 'vulkan' in x.get('api','vulkan').split(',')]


def generate(xml, out):
    registry = etree.parse(xml)
    types = {x.get('name') or x.findtext('name'):x for x in children(registry.find('types'),'type')}
    commands = {x.get('name') or x.findtext('proto/name'):x
                for x in children(registry.find('commands'),'command')}
    out.mkdir(exist_ok=True,parents=True)
    emitted = {}
    converters = []
    calls = []

    def handle(t):
        return t in types and types[t].get('category')=='handle'

    def convert(t, a, count):
        if t=='char':
            return f'strings(ctx,{a},{count})' if count else f'string(ctx,{a})'
        if t=='void':
            return f'copy_in(ctx,{a},{count},1)'
        if handle(t):
            return f'objects(ctx,{a},{count},"{t}")'
        if fields(t):
            return f'in_{t}(ctx,{a},{count})'
        return f'copy_in(ctx,{a},{count},sizeof({t}))'

    def fields(t):
        if t in emitted:
            return emitted[t]
        emitted[t] = False
        if t not in types:
            return False
        lines = []
        for x in children(types[t],'member'):
            key,typ = x.findtext('name'),x.findtext('type')
            ref = f'v->{key}'
            addr = f'(u64){ref}'
            if key=='pNext':
                value = 'features(ctx,(u64)v->pNext,0)' if t=='VkDeviceCreateInfo' else 'NULL'
            elif '*' in ''.join(x.itertext()):
                length = x.get('len','')
                if length.startswith('latexmath'):
                    count = 'v->codeSize/4' if key=='pCode' else '(v->rasterizationSamples+31)/32'
                elif length=='null-terminated':
                    count = ''
                else:
                    count = 'v->'+length.split(',')[0] if length else '1'
                value = convert(typ,addr,count)
                if t=='VkWriteDescriptorSet':
                    valid = {'pBufferInfo':'v->descriptorType>=6 && v->descriptorType<=9',
                             'pImageInfo':'v->descriptorType<=3 || v->descriptorType==10',
                             'pTexelBufferView':'v->descriptorType==4 || v->descriptorType==5'}
                    value = f'({valid[key]})?{value}:NULL'
            elif handle(typ):
                value = f'({typ})object(ctx,{addr},"{typ}")'
            elif typ=='VkImageLayout':
                value = f'layout({ref})'
            elif fields(typ):
                lines.append(f'        fix_{typ}(ctx,&{ref});')
                continue
            else:
                continue
            lines.append(f'        {ref}={value};')
        if lines:
            emitted[t] = True
            converters.extend([f'static void fix_{t}(Call *ctx,{t} *v){{',
                               '        (void)ctx;',*lines,'}'])
        return emitted[t]

    for name in sorted(COMMANDS):
        node = commands[name]
        if node.get('alias'):
            node = commands[node.get('alias')]
        rows = children(node,'param')
        args,after,lines = [],[],[f'    if(IS("{name}")){{']
        proc = name
        if name=='vkCmdPushDescriptorSetKHR':
            lines += ['        PFN_vkCmdPushDescriptorSetKHR push=NULL;',
                      '        PFN_vkVoidFunction fn=vkGetDeviceProcAddr(g->device,name);',
                      '        if(!fn) return VKERR;',
                      '        memcpy(&push,&fn,sizeof push);']
            proc = 'push'
        for i,x in enumerate(rows):
            t,key = x.findtext('type'),x.findtext('name')
            decl = ''.join(x.itertext())
            addr = f'A({i})'
            length = x.get('len','')
            count = length or '1'
            if length.startswith('p') and '->' not in length:
                count = '*'+length
            if ('*' in decl or handle(t)) and not x.get('optional','').startswith('true'):
                required = f'{count} && ' if length and length!='null-terminated' else ''
                lines.append(f'        if({required}!{addr}) return VKERR;')
            if t=='VkAllocationCallbacks':
                lines.append(f'        if({addr}) return VKERR;')
                args.append('NULL')
                continue
            if '*' in decl and 'const' in decl:
                value = convert(t,addr,'' if length=='null-terminated' else count)
                typ = 'const '+t+' *'
            elif '*' in decl:
                typ = t+' *'
                if handle(t):
                    lines.append('        if(ctx->failed) return VKERR;')
                    lines.append(f'        u64 capacity={addr}?{count}:0;')
                    value = f'capacity?temp(ctx,capacity,sizeof({t})):NULL'
                    after.append(f'        if(result>=0 && {key}) for(u64 j=0;j<capacity && j<{count};j++)')
                    after.append(f'            PUT({addr}+8*j,8,token(g,(u64){key}[j],"{t}"));')
                    if name=='vkCreateDevice':
                        after.append('        if(!result){g->physical=physicalDevice;g->device=*pDevice;}')
                    if name=='vkGetDeviceQueue':
                        after.append('        if(!g->queue){g->queue=*pQueue;g->family=queueFamilyIndex;}')
                    if name=='vkAllocateMemory':
                        after.append('        if(!result) g->handles[GET(A(3),8)-VKTOKEN].size=pAllocateInfo->allocationSize;')
                elif t in ('VkPhysicalDeviceFeatures2','VkPhysicalDeviceProperties2'):
                    value = f'copy_in(ctx,{addr},1,sizeof({t}))'
                    lines.append(f'        {typ}{key}={value};')
                    lines.append(f'        if(!{key}) return VKERR;')
                    lines.append(f'        {key}->pNext=features(ctx,(u64){key}->pNext,1);')
                    after.append(f'        memcpy(M({addr}+16,sizeof({t})-16),(u8 *){key}+16,sizeof({t})-16);')
                    args.append(key)
                    continue
                else:
                    size = '1' if t=='void' else f'sizeof({t})'
                    value = f'{addr}?output(ctx,{addr},{count},{size}):NULL'
            elif handle(t):
                typ,value = t+' ',f'({t})object(ctx,{addr},"{t}")'
            elif t=='float':
                typ,value = 'float ',f'fp_arg(m,{i})'
            elif t=='VkImageLayout':
                typ,value = t+' ',f'layout(({t}){addr})'
            else:
                typ,value = t+' ',f'({t}){addr}'
            lines.append(f'        {typ}{key}={value};')
            args.append(key)
        call = proc+'('+','.join(args)+')'
        lines.append('        if(ctx->failed) return VKERR;')
        if node.findtext('proto/type')=='void':
            lines.append(f'        {call};')
        else:
            lines.append(f'        result={call};')
        if name.startswith('vkDestroy') or name=='vkFreeMemory':
            after.append('        drop(g,A(1));')
        if name=='vkFreeDescriptorSets':
            after.append('        if(!result) for(u32 j=0;j<U(2);j++) drop(g,GET(A(3)+8ull*j,8));')
        calls.extend(lines+after+['        return (u32)result;','    }'])

    # Declare only converters that actually take guest pointers.
    used = '\n'.join(converters+calls)
    decl,body = [],[]
    for t in sorted(emitted):
        if not emitted[t] or f'in_{t}(' not in used:
            continue
        proto = f'static {t} *in_{t}(Call *ctx,u64 addr,u64 count)'
        decl.append(proto+';')
        body.extend([proto+'{',f'    {t} *v=copy_in(ctx,addr,count,sizeof({t}));',
                     f'    if(v) for(u64 i=0;i<count;i++) fix_{t}(ctx,v+i);','    return v;','}'])
    for stem,lines in [('types',decl+converters+body),('calls',calls)]:
        includes = []
        for i in range(0,len(lines),350):
            filename = f'vk_{stem}_{i}.inc'
            (out/filename).write_text('\n'.join(lines[i:i+350])+'\n')
            includes.append(f'#include "{filename}"')
        (out/f'vk_{stem}.inc').write_text('\n'.join(includes)+'\n')
