"""Typed desktop GL adapters. Only explicit signatures can cross the guest boundary."""
from pathlib import Path

# Fixed-width values plus pointer spans. Numeric buffer offsets are distinct from addresses.
TYPES = {'u':'u32','i':'int','f':'float','b':'u8','d':'double','q':'s64','s':'const char *',
         'v':'void','r':'const void *','w':'void *','o':'const void *'}
FIXED = {
    '': 'Finish Flush End PopMatrix PushMatrix PopAttrib LoadIdentity',
    'u': 'Clear Enable Disable ActiveTexture ClientActiveTexture DepthFunc CullFace FrontFace '
         'BlendEquation StencilMask ReadBuffer DrawBuffer CompileShader LinkProgram DeleteProgram '
         'DeleteShader UseProgram ValidateProgram EnableVertexAttribArray DisableVertexAttribArray '
         'BindVertexArray GenerateMipmap MatrixMode PushAttrib Begin EndQuery ShadeModel '
         'EnableClientState DisableClientState ActiveTextureARB ClientActiveTextureARB',
    'ff': 'PolygonOffset DepthRangef TexCoord2f Vertex2f',
    'fff': 'Normal3f Vertex3f Color3f Translatef Scalef',
    'uf': 'AlphaFunc Fogf LightModelf',
    'uff': 'MultiTexCoord2fARB',
    'dddddd': 'Ortho Frustum',
    'b': 'DepthMask',
    'f': 'LineWidth PointSize ClearDepthf',
    'd': 'ClearDepth',
    'dd':'DepthRange',
    'uu': 'BindTexture BlendFunc BlendEquationSeparate PolygonMode Hint AttachShader DetachShader '
          'BindBuffer BindFramebuffer BindRenderbuffer BindSampler BeginQuery VertexAttribDivisor ColorMaterial '
          'Enablei Disablei StencilMaskSeparate',
    'i': 'ClearStencil',
    'uiiiiiii': 'CopyTexSubImage2D',
    'iuio': 'VertexPointer TexCoordPointer ColorPointer',
    'uio': 'NormalPointer',
    'ui': 'PixelStorei Fogi LightModeli PatchParameteri',
    'uui': 'TexParameteri SamplerParameteri TexEnvi TexGeni',
    'uuf': 'TexParameterf SamplerParameterf TexEnvf Lightf Materialf',
    'uuu': 'StencilOp BindBufferBase TexBuffer BlendEquationSeparatei BlendEquationSeparateiARB',
    'uuuuu': 'BlendFuncSeparatei BlendFuncSeparateiARB',
    'ubbbb': 'ColorMaski',
    'uifi': 'ClearBufferfi',
    'uuqqq': 'CopyBufferSubData',
    'uiu': 'StencilFunc',
    'uii': 'DrawArrays',
    'uiii': 'DrawArraysInstanced',
    'uuuu': 'BlendFuncSeparate StencilOpSeparate FramebufferRenderbuffer',
    'uuiu':'StencilFuncSeparate',
    'iiii':'Viewport Scissor Uniform3i',
    'bbbb':'ColorMask Color4ub',
    'ffff':'ClearColor BlendColor Color4f Rotatef',
    'uuii':'RenderbufferStorage',
    'uuuui':'FramebufferTexture2D',
    'uuui':'FramebufferTexture',
    'uuuii':'FramebufferTextureLayer',
    'uiuii':'TexStorage2D RenderbufferStorageMultisample',
    'uiuiib':'TexImage2DMultisample TexStorage2DMultisample',
    'uiuiii':'TexStorage3D',
    'iiiiiiiiuu':'BlitFramebuffer',
    'ii':'Uniform1i',
    'iii':'Uniform2i',
    'iiiii':'Uniform4i',
    'iu':'Uniform1ui',
    'iuu':'Uniform2ui',
    'iuuu':'Uniform3ui',
    'iuuuu':'Uniform4ui',
    'if':'Uniform1f',
    'iff':'Uniform2f',
    'ifff':'Uniform3f',
    'iffff':'Uniform4f',
    'uiuo':'DrawElements',
    'uiuoi':'DrawElementsInstanced DrawElementsBaseVertex',
    'uiuoii':'DrawElementsInstancedBaseVertex',
    'uiuoiu':'DrawElementsInstancedBaseInstance',
    'uiuoiiu':'DrawElementsInstancedBaseVertexBaseInstance',
    'uiiiu':'DrawArraysInstancedBaseInstance',
    'uiubio':'VertexAttribPointer',
    'uiuio':'VertexAttribIPointer',
    'uus':'BindAttribLocation BindFragDataLocation',
}
SPECIAL = {
    'LoadMatrixf':('v','rM'), 'MultMatrixf':('v','rM'),
    'Fogfv':('v','urV'), 'LightModelfv':('v','urV'),
    'Materialfv':('v','uurV'), 'Lightfv':('v','uurV'), 'TexEnvfv':('v','uurV'),
    'TexParameterfv':('v','uurV'), 'PointParameterf':('v','uf'),
    'CreateProgram':('u',''), 'CreateShader':('u','u'), 'GetError':('u',''),
    'GetUniformLocation':('i','us'), 'GetAttribLocation':('i','us'),
    'GetUniformBlockIndex':('u','us'), 'GetFragDataLocation':('i','us'),
    'CheckFramebufferStatus':('u','u'),'IsEnabled':('b','u'),'IsTexture':('b','u'),
    'IsBuffer':('b','u'),'IsFramebuffer':('b','u'),'IsProgram':('b','u'),
    'GetTexParameteriv':('v','uuwT'),
    'GetShaderiv':('v','uuw4'), 'GetProgramiv':('v','uuw4'),
    'GetAttachedShaders':('v','uiw4w4*'),
    'GetActiveUniform':('v','uuiw4w4w4wB'), 'GetActiveAttrib':('v','uuiw4w4w4wB'),
    'GetBufferParameteriv':('v','uuw4'),'GetQueryObjectuiv':('v','uuw4'),
    'GetShaderInfoLog':('v','uiw4wN'), 'GetProgramInfoLog':('v','uiw4wN'),
    'BufferData':('v','uqrNu'),'BufferStorage':('v','uqrNu'),'BufferSubData':('v','uqqrB'),
    'BindBufferRange':('v','uuuqq'), 'UniformBlockBinding':('v','uuu'),
    'DrawBuffers':('v','irA'),'DeleteTextures':('v','irA'),
    'TexImage2D':('v','uiiiiiuurP'), 'TexSubImage2D':('v','uiiiiiuurS'),
    'TexImage3D':('v','uiiiiiiuurX'), 'TexSubImage3D':('v','uiiiiiiiuurY'),
    'CompressedTexImage2D':('v','uiuiiiirC'),
    'CompressedTexSubImage2D':('v','uiiiiiuirD'),
    'GetIntegerv':('v','uwG'),'GetFloatv':('v','uwG'),
    'GetBooleanv':('v','uwG'),'ReadPixels':('v','iiiiuuwR'),
    'ClearBufferfv':('v','uirE'),'ClearBufferiv':('v','uirE'),'ClearBufferuiv':('v','uirE'),
    'SamplerParameterfv':('v','uurV'),
    'GetActiveUniformBlockiv':('v','uuuwH'), 'GetActiveUniformBlockName':('v','uuiw4wB'),
    'GetActiveUniformsiv':('v','uirJuwJ'), 'GetProgramInterfaceiv':('v','uuuw4'),
    'GetProgramResourceName':('v','uuuiw4wK'),
    'GetProgramResourceiv':('v','uuuirLiw4wQ'),
}
# These touch every image layer, so their spans come from volume().
VOLUMES = ('TexImage3D','TexSubImage3D')
SPANS = {'T':'U(1)==0x1004?16:4','M':'64','V':'16','4':'4','N':'A(1)','B':'A(2)','A':'4ull*U(0)','C':'U(6)','D':'U(7)',
         'G':'query_size(U(0))', 'P':'pixels(m,3,6)', 'S':'pixels(m,4,6)', 'R':'pixels(m,2,4)',
         'X':'volume(m,3,7)', 'Y':'volume(m,5,8)', 'E':'U(0)==0x1800?16:4',
         'H':'U(2)==0x8a43?4096:4', 'J':'4ull*U(1)', 'K':'A(3)', 'L':'4ull*U(3)', 'Q':'4ull*U(5)'}


def commands():
    table={word:('v',sig) for sig,words in FIXED.items() for word in words.split()}
    table.update(SPECIAL)
    for group in 'Textures Buffers VertexArrays Framebuffers Renderbuffers Samplers Queries'.split():
        table['Gen'+group]=('v','iwA')
        table['Delete'+group]=('v','irA')
    for count in range(1,5):
        for ty in ('i','f','ui'):
            table[f'Uniform{count}{ty}v']=('v',f'iir{count*4}*')
        if count>1:
            table[f'UniformMatrix{count}fv']=('v',f'iibr{count*count*4}*')
    return table


def preamble(key):
    if key.startswith('Draw'):
        yield 'coherent(m,g);'
    if key in ('VertexPointer','TexCoordPointer','ColorPointer','NormalPointer','DrawArrays',
               'DrawElements','EnableClientState','DisableClientState','VertexAttribPointer','VertexAttribIPointer'):
        yield 'if(client_command(m,g,name)) return 0;'
    if key in ('Enable','Disable','DepthFunc','BlendFunc','Viewport','Scissor','DepthMask','CullFace','FrontFace'):
        yield f'if(redundant(&g->state,SET_{key},&m->cpu)) return 0;'
    if key=='Begin':
        yield 'g->state.immediate=1;'
    if key=='End':
        yield 'g->state.immediate=0;'
    if key in ('PopAttrib','BlendFuncSeparate') or key.startswith(('Enablei','Disablei','BlendFuncSeparatei')):
        yield 'g->state.valid=0;'
    if key=='BufferData':
        yield 'mapped_buffer(m,g,name,proc);'
    if key=='DeleteBuffers':
        yield 'delete_mappings(m,g);'


def emit(key,result,signature):
    sig=signature
    args,types,checks=[],[],[]
    while sig:
        t,sig=sig[0],sig[1:]
        j=len(args)
        types.append(TYPES[t])
        if t in 'rw':
            if sig.endswith('*') and sig[:-1].isdigit():
                size=f'{sig[:-1]}ull*U(1)'
                sig=''
            else:
                size,sig=SPANS[sig[0]],sig[1:]
            expr=f'pointer(m,{j},{size},{int(t=="w")})'
            if key in ('GetTexParameteriv','GenTextures','DeleteTextures','GetBooleanv','GetFloatv',
                       'MultMatrixf','LoadMatrixf','TexImage2D','TexSubImage2D',*VOLUMES):
                guard=f'A({j}) && ' if key in ('TexImage2D','TexImage3D') else ''
                checks.append(f'if({guard}!w_try_ptr(m,A({j}),{size},{int(t=="w")})) return 0;')
        elif t=='o':
            expr=f'offset(m,{j},{int(key.startswith("Draw"))})'
        elif t=='s':
            expr=f'STR(A({j}))'
        elif t=='f':
            expr=f'scalar(m,{j})'
        elif t=='d':
            expr=f'w_double(m,{j})'
        else:
            expr=f'({TYPES[t]})A({j})'
        args.append(expr)
    body=[*preamble(key),f'typedef {TYPES[result]} (APIENTRY *F)({",".join(types) or "void"});',
          'F fn;memcpy(&fn,&proc,sizeof fn);']
    if key.startswith('Draw') and key not in ('DrawBuffers','DrawBuffer'):
        body.append('++m->d.draws;')
    if 'o' in signature:
        body.append(f'if(!buffer_bound({int(key.startswith("Draw"))})) return 0;')
    if key.startswith('Get') and key.endswith('InfoLog'):
        body.append('if(U(1)>m->capacity) return 0;')
    if key in ('ReadPixels','TexImage2D','TexSubImage2D','CompressedTexImage2D','CompressedTexSubImage2D',*VOLUMES):
        body.append('if(!pixel_state()) return 0;')
    if key in VOLUMES:
        body.append('if(!volume_state()) return 0;')
    body.extend(checks)
    call='fn('+','.join(args)+')'
    body.append((call+';return 0;') if result=='v' else 'return (u32)'+call+';')
    return '{'+''.join(body)+'}'


def generate(out: Path):
    out.mkdir(parents=True,exist_ok=True)
    table=commands()
    names=['"gl'+n+'",' for n in table]
    names.extend(['"glGetString",','"glGetStringi",','"glShaderSource",',
                  '"glFenceSync",','"glDeleteSync",','"glClientWaitSync",','"glWaitSync",',
                  '"glGetSynciv",','"glIsSync",',
                  '"glMapBufferRange",','"glUnmapBuffer",','"glFlushMappedBufferRange",'])
    (out/'gl_names.inc').write_text('\n'.join(names)+'\n')
    (out/'gl_calls.inc').write_text('\n'.join(f'case {i}: '+emit(k,*v) for i,(k,v) in enumerate(table.items()))+'\n')
