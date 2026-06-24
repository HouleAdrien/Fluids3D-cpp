#include "../headers/TallCellFlip.h"
#include "../headers/SWEFluid.h"
#include <QOpenGLContext>
#include <QDebug>
#include <QElapsedTimer>
#include <random>
#include <vector>
#include <cmath>

// ---- env helpers (calibration without recompiling) ----
static int   envI(const char* k,int d){ bool ok=false; int v=qEnvironmentVariable(k).toInt(&ok); return ok?v:d; }
static float envF(const char* k,float d){ bool ok=false; float v=qEnvironmentVariable(k).toFloat(&ok); return ok?v:d; }

TallCellFlip::TallCellFlip(GridGeometry* grid, float waterBase) : m_grid(grid), m_base(waterBase) {
    m_nx = envI("FLUIDS_FLIP_NX", 64);
    m_ny = envI("FLUIDS_FLIP_NY", 24);
    m_nz = envI("FLUIDS_FLIP_NZ", 64);
    // Default h: nx cells span the full grid width (the slab covers the entire water area, like the
    // water plane). Larger cells = broad coverage at constant cost (see seedParticles).
    m_h  = envF("FLUIDS_FLIP_H", std::max(grid->gridWidth/float(m_nx), grid->gridDepth/float(m_nz)));
    m_jacobiIters = envI("FLUIDS_FLIP_JACOBI", 40);  // RB-GS sweeps (2 dispatches each)
    m_ppc         = envI("FLUIDS_FLIP_PPC", 8);   // higher ppc fills the sheet with no gaps
    m_volStiff    = envF("FLUIDS_FLIP_VOLK", 1.0f);   // 0 -> disable volume control
    m_flipness    = envF("FLUIDS_FLIP_FLIPNESS", 0.0f);    // pure APIC by default
    m_sor         = envF("FLUIDS_FLIP_SOR", 1.3f);          // Poisson SOR factor (1=pure GS; >1.5 unstable here)
    m_extrapSweeps= envI("FLUIDS_FLIP_EXTRAP", 4);          // air-velocity extrapolation sweeps
    m_reseedEvery = envI("FLUIDS_FLIP_RESEED", 8);          // reseeding every N steps (0=off)
    m_hydro       = envI("FLUIDS_FLIP_HYDRO", 0)!=0;        // grid-side gravity + warm-start (default off)
    // The narrow-range filter (sigma=1.2) smooths a CONTINUOUS CAULIFLOWER; it does not fill HOLES.
    // So we keep splats LARGE and contiguous (solid surface depth, no gaps); the filter + tight clamp
    // (see render: sigmaD=0.5*radius, multiple iterations) then flatten the per-sphere bumps.
    // (Small splats -> holes -> carpet of spheres -> worse; lesson from the first capture.)
    m_radius      = envF("FLUIDS_FLIP_RADIUS", 0.9f*m_h);
}

TallCellFlip::~TallCellFlip() {
    if (!m_ready) return;
    GLuint bufs[] = {m_posBuf,m_velBuf,m_cBuf,m_sumU,m_wU,m_sumV,m_wV,m_sumW,m_wW,
                     m_velU,m_origU,m_velV,m_origV,m_velW,m_origW,m_div,m_p0,m_p1,
                     m_cellType,m_solidMask,m_groundBuf,m_count,m_inflowBuf,
                     m_rank,m_deficit,m_surplus,m_rsCtr,m_surfBuf};
    glDeleteBuffers(int(sizeof(bufs)/sizeof(GLuint)), bufs);
    if (m_depthTex) glDeleteTextures(1,&m_depthTex);
    if (m_thickTex) glDeleteTextures(1,&m_thickTex);
    if (m_depth2Tex) glDeleteTextures(1,&m_depth2Tex);
    if (m_depthRb)  glDeleteRenderbuffers(1,&m_depthRb);
    if (m_depthFbo) glDeleteFramebuffers(1,&m_depthFbo);
    if (m_thickFbo) glDeleteFramebuffers(1,&m_thickFbo);
    if (m_blurFbo)  glDeleteFramebuffers(1,&m_blurFbo);
    if (m_renderVAO) glDeleteVertexArrays(1,&m_renderVAO);
    delete m_p2g; delete m_norm; delete m_diverg; delete m_jacobi; delete m_subtract; delete m_extrap; delete m_reseed; delete m_gravProg; delete m_g2p;
    delete m_depthProg; delete m_thickProg; delete m_surfProg; delete m_blurProg;
}

QOpenGLShaderProgram* TallCellFlip::makeCompute(const char* path){
    auto* p=new QOpenGLShaderProgram();
    if(!p->addShaderFromSourceFile(QOpenGLShader::Compute,path)) qWarning()<<"[FLIP] compute FAIL"<<path<<p->log();
    if(!p->link()) qWarning()<<"[FLIP] link FAIL"<<path<<p->log();
    return p;
}
QOpenGLShaderProgram* TallCellFlip::makeRender(const char* vs,const char* fs){
    auto* p=new QOpenGLShaderProgram();
    p->addShaderFromSourceFile(QOpenGLShader::Vertex,vs);
    p->addShaderFromSourceFile(QOpenGLShader::Fragment,fs);
    if(!p->link()) qWarning()<<"[FLIP] render link FAIL"<<vs<<fs<<p->log();
    return p;
}
GLuint TallCellFlip::makeBuf(GLsizeiptr bytes,const void* data,GLenum usage){
    GLuint b=0; glGenBuffers(1,&b);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,b);
    glBufferData(GL_SHADER_STORAGE_BUFFER,bytes,data,usage);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,0);
    return b;
}

void TallCellFlip::init(){
    initializeOpenGLFunctions();
    m_p2g     = makeCompute(":/flip_p2g.comp");
    m_norm    = makeCompute(":/flip_normalize.comp");
    m_diverg  = makeCompute(":/flip_divergence.comp");
    m_jacobi  = makeCompute(":/flip_jacobi.comp");
    m_subtract= makeCompute(":/flip_subtract.comp");
    m_extrap  = makeCompute(":/flip_extrapolate.comp");
    m_reseed  = makeCompute(":/flip_reseed.comp");
    m_gravProg= makeCompute(":/flip_gravity.comp");
    m_g2p     = makeCompute(":/flip_g2p.comp");
    m_depthProg= makeRender(":/flip_point_vshader.glsl", ":/flip_depth_fshader.glsl");
    m_thickProg= makeRender(":/flip_point_vshader.glsl", ":/flip_thick_fshader.glsl");
    m_surfProg = makeRender(":/flip_fullscreen_vshader.glsl", ":/flip_surface_fshader.glsl");
    m_blurProg = makeRender(":/flip_fullscreen_vshader.glsl", ":/flip_depth_blur_fshader.glsl");
    glGenVertexArrays(1,&m_renderVAO);
    seedParticles();
    m_ready = true;
    qDebug()<<"[FLIP] pret. dalle"<<m_nx<<"x"<<m_ny<<"x"<<m_nz<<"h="<<m_h
            <<"origin"<<m_origin<<"particules"<<m_nP;
}

void TallCellFlip::seedParticles(){
    const int W=m_grid->gridWidth, D=m_grid->gridDepth; (void)W; (void)D;
    // Mode B: the slab covers the ENTIRE water area (same extent as the water plane), origin at the
    // grid corner. Dry columns (terrain above the water sheet) receive no particles.
    float ox = envF("FLUIDS_FLIP_OX", 0.0f);
    float oz = envF("FLUIDS_FLIP_OZ", 0.0f);
    auto wx=[&](int i){ return ox + (i+0.5f)*m_h; };
    auto wz=[&](int k){ return oz + (k+0.5f)*m_h; };

    // ground field (bathymetry) at cell centers + minimum to anchor the slab vertically
    std::vector<float> ground(m_nx*m_nz);
    float gmin=1e9f;
    for(int k=0;k<m_nz;k++) for(int i=0;i<m_nx;i++){
        float g=m_grid->getHeightAtPosition(wx(i), wz(k));
        ground[i+m_nx*k]=g; gmin=std::min(gmin,g);
    }
    // vertical: from the bottom (below gmin) up past the resting water surface; m_ny auto-sized (unless overridden).
    float oy = envF("FLUIDS_FLIP_OY", gmin - m_h);
    bool okNY=false; qEnvironmentVariable("FLUIDS_FLIP_NY").toInt(&okNY);
    if(!okNY) m_ny = std::max(8, std::min(48, int(std::ceil((m_base+8.0f - oy)/m_h))+1));

    m_origin = QVector3D(ox,oy,oz);
    m_centroid = m_origin + QVector3D(m_nx*m_h*0.5f, 0.0f, m_nz*m_h*0.5f);
    m_centroid.setY(m_base);
    auto cellY=[&](int j){ return oy + (j+0.5f)*m_h; };

    // Fill the slab up to the SWE water surface per column (ground + SWE depth = fluid height).
    // Water fills UP TO the sheet, not above it -> volumetrically flush with the SWE layer from
    // the start (the sheet is not flat: surf ~14.5..20.7, see fieldStats).
    // Fallback = resting level m_base (dry column / field not ready -> keep wd>0.05 & cap +8m).
    if(m_swe) m_swe->syncFieldFromGPU();
    std::vector<float> surf(m_nx*m_nz, m_base);
    if(m_swe) for(int k=0;k<m_nz;k++) for(int i=0;i<m_nx;i++){
        float wd = m_swe->getWaterHeight(wx(i), wz(k));      // SWE water depth
        float s  = ground[i+m_nx*k] + wd;                     // fluid surface = fluidHeight
        if(wd>0.05f && s<m_base+8.0f) surf[i+m_nx*k]=s;
    }

    std::vector<int> solid(nCells(),0);
    for(int k=0;k<m_nz;k++) for(int j=0;j<m_ny;j++) for(int i=0;i<m_nx;i++){
        bool s = (i==0||i==m_nx-1||k==0||k==m_nz-1||j==0) || (cellY(j) <= ground[i+m_nx*k]);
        solid[i+m_nx*(j+m_ny*k)] = s?2:0;
    }

    // sea side = boundary with the lowest mean elevation -> place the wavemaker + onshore direction
    auto meanG=[&](int i0,int i1,int k0,int k1){ double s=0; int n=0;
        for(int k=k0;k<=k1;k++)for(int i=i0;i<=i1;i++){s+=ground[i+m_nx*k];n++;} return float(s/std::max(n,1)); };
    float gMinX=meanG(1,1,1,m_nz-2), gMaxX=meanG(m_nx-2,m_nx-2,1,m_nz-2);
    float gMinZ=meanG(1,m_nx-2,1,1), gMaxZ=meanG(1,m_nx-2,m_nz-2,m_nz-2);
    int seaSide=0; float best=gMinX;             // 0:-x 1:+x 2:-z 3:+z
    if(gMaxX<best){best=gMaxX;seaSide=1;} if(gMinZ<best){best=gMinZ;seaSide=2;} if(gMaxZ<best){best=gMaxZ;seaSide=3;}
    QVector3D onshore(0,0,0);
    if(seaSide==0) onshore=QVector3D( 1,0,0); else if(seaSide==1) onshore=QVector3D(-1,0,0);
    else if(seaSide==2) onshore=QVector3D(0,0, 1); else onshore=QVector3D(0,0,-1);
    m_seaSide=seaSide; m_onshore=onshore;            // drives the wavemaker at the sea-side boundary
    m_alongLen = (seaSide<2)? m_nz : m_nx;
    m_inletBand= envI("FLUIDS_FLIP_INBAND", 8);
    m_inGain   = envF("FLUIDS_FLIP_INGAIN", 0.4f);
    m_inLift   = envF("FLUIDS_FLIP_INLIFT", 6.0f);

    // The slab starts at REST (no scripted dam by default); the SWE incident wave injected at the
    // sea-side boundary (see step()) is now the driver. Knobs kept for experimentation.
    const float damH   = envF("FLUIDS_FLIP_DAMH", 0.0f);   // dam overelevation (m; 0 = at rest)
    const float damFrac= envF("FLUIDS_FLIP_DAMFRAC", 0.35f);
    const float v0     = envF("FLUIDS_FLIP_V0", 0.0f);     // initial onshore push (m/s)
    const int   ppc    = m_ppc;                            // particles per cell (target density)

    auto inDam=[&](int i,int k){
        if(seaSide==0) return i < int(m_nx*damFrac);
        if(seaSide==1) return i > int(m_nx*(1.0f-damFrac));
        if(seaSide==2) return k < int(m_nz*damFrac);
        return k > int(m_nz*(1.0f-damFrac));
    };

    std::mt19937 rng(1234567u);
    std::uniform_real_distribution<float> U(0.f,1.f);
    std::vector<float> posv, velv;
    posv.reserve(nCells()*ppc*4/4);
    for(int k=0;k<m_nz;k++) for(int j=0;j<m_ny;j++) for(int i=0;i<m_nx;i++){
        int c=i+m_nx*(j+m_ny*k);
        if(solid[c]==2) continue;
        // -m_radius: screen-space surfacing (sphere splats) raises the reconstructed surface by
        // ~1 radius; fill 1 radius BELOW the SWE sheet so the reconstructed surface lands ON the
        // sheet, not above it.
        float level = surf[i+m_nx*k] - m_radius + (inDam(i,k)? damH : 0.0f);
        if(cellY(j) > level) continue;                       // above the SWE water surface
        for(int p=0;p<ppc;p++){
            float px=ox+(i+U(rng))*m_h, py=oy+(j+U(rng))*m_h, pz=oz+(k+U(rng))*m_h;
            posv.push_back(px); posv.push_back(py); posv.push_back(pz); posv.push_back(1.0f);
            velv.push_back(onshore.x()*v0); velv.push_back(0.0f); velv.push_back(onshore.z()*v0); velv.push_back(0.0f);
        }
    }
    m_nP = int(posv.size()/4);

    // --- GPU buffer allocation ---
    m_posBuf = makeBuf(GLsizeiptr(posv.size()*sizeof(float)), posv.data(), GL_DYNAMIC_DRAW);
    m_velBuf = makeBuf(GLsizeiptr(velv.size()*sizeof(float)), velv.data(), GL_DYNAMIC_DRAW);
    std::vector<float> cz(size_t(m_nP)*3*4, 0.0f);   // APIC: C = 0 at rest (3 vec4/particle)
    m_cBuf = makeBuf(GLsizeiptr(cz.size()*sizeof(float)), cz.data(), GL_DYNAMIC_DRAW);
    auto zI = std::vector<int>(std::max({nU(),nV(),nW()}),0);
    m_sumU=makeBuf(nU()*sizeof(int),nullptr,GL_DYNAMIC_DRAW); m_wU=makeBuf(nU()*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_sumV=makeBuf(nV()*sizeof(int),nullptr,GL_DYNAMIC_DRAW); m_wV=makeBuf(nV()*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_sumW=makeBuf(nW()*sizeof(int),nullptr,GL_DYNAMIC_DRAW); m_wW=makeBuf(nW()*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_velU=makeBuf(nU()*sizeof(float),nullptr,GL_DYNAMIC_DRAW); m_origU=makeBuf(nU()*sizeof(float),nullptr,GL_DYNAMIC_DRAW);
    m_velV=makeBuf(nV()*sizeof(float),nullptr,GL_DYNAMIC_DRAW); m_origV=makeBuf(nV()*sizeof(float),nullptr,GL_DYNAMIC_DRAW);
    m_velW=makeBuf(nW()*sizeof(float),nullptr,GL_DYNAMIC_DRAW); m_origW=makeBuf(nW()*sizeof(float),nullptr,GL_DYNAMIC_DRAW);
    m_div=makeBuf(nCells()*sizeof(float),nullptr,GL_DYNAMIC_DRAW);
    m_p0=makeBuf(nCells()*sizeof(float),nullptr,GL_DYNAMIC_DRAW);
    m_p1=makeBuf(nCells()*sizeof(float),nullptr,GL_DYNAMIC_DRAW);
    m_cellType=makeBuf(nCells()*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_count=makeBuf(nCells()*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    // reseeding: per-cell rank (nCells), deficit/surplus lists (cap = nP), 2 counters.
    m_rank   =makeBuf(nCells()*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_deficit=makeBuf(std::max(1,m_nP)*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_surplus=makeBuf(std::max(1,m_nP)*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_rsCtr  =makeBuf(2*sizeof(int),nullptr,GL_DYNAMIC_DRAW);
    m_surfBuf=makeBuf(m_nx*m_nz*sizeof(float),nullptr,GL_DYNAMIC_DRAW);   // SWE surface Y per column
    m_inflowBuf=makeBuf(2*std::max(m_nx,m_nz)*sizeof(float),nullptr,GL_DYNAMIC_DRAW);
    m_solidMask=makeBuf(nCells()*sizeof(int),solid.data(),GL_STATIC_DRAW);
    m_groundBuf=makeBuf(m_nx*m_nz*sizeof(float),ground.data(),GL_STATIC_DRAW);
}

// ---- clear an int buffer to zero via the clear shader ----
static void clearInt(QOpenGLShaderProgram* prog, QOpenGLExtraFunctions* ef, GLuint buf, int count){
    prog->bind(); prog->setUniformValue("count",count);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,buf);
    ef->glDispatchCompute((count+255)/256,1,1);
}

void TallCellFlip::step(float dt){
    if(!m_ready) return;
    QOpenGLExtraFunctions* ef = this; // (this inherits QOpenGLExtraFunctions)
    // ponytail: FLUIDS_FLIP_PROFILE=1 -> glFinish + timer (measures GPU solver cost).
    // glFinish stalls the pipeline, so reserve for profiling; off in normal use.
    static bool prof = qEnvironmentVariable("FLUIDS_FLIP_PROFILE")=="1";
    static QElapsedTimer st; static double sacc=0; static int scnt=0;
    if(prof){ glFinish(); st.restart(); }
    const int gP=(m_nP+255)/256;
    const int gcx=(m_nx+7)/8, gcy=(m_ny+7)/8;

    // Sample the incoming SWE wave along the sea-side boundary -> buffer (onshore velocity,
    // surface Y) per column. globalGridInfos must be fresh (glwidget calls syncFieldFromGPU
    // before the FLIP step loop). Samples 2 cells back from the wall (stable reads).
    const bool inOn = (m_swe!=nullptr);
    if(inOn){
        std::vector<float> inflow(2*m_alongLen);
        const int b=2;
        for(int c=0;c<m_alongLen;c++){
            float sx,sz;
            if(m_seaSide==0){ sx=m_origin.x()+(b+0.5f)*m_h;          sz=m_origin.z()+(c+0.5f)*m_h; }
            else if(m_seaSide==1){ sx=m_origin.x()+(m_nx-1-b+0.5f)*m_h; sz=m_origin.z()+(c+0.5f)*m_h; }
            else if(m_seaSide==2){ sx=m_origin.x()+(c+0.5f)*m_h;       sz=m_origin.z()+(b+0.5f)*m_h; }
            else                 { sx=m_origin.x()+(c+0.5f)*m_h;       sz=m_origin.z()+(m_nz-1-b+0.5f)*m_h; }
            QVector2D v = m_swe->getWaterVelocity(sx,sz);
            float un = v.x()*m_onshore.x() + v.y()*m_onshore.z();   // onshore component
            float surfY = m_swe->getWaterHeight(sx,sz) + m_grid->getHeightAtPosition(sx,sz);
            inflow[2*c]=un; inflow[2*c+1]=surfY;
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,m_inflowBuf);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER,0,GLsizeiptr(inflow.size()*sizeof(float)),inflow.data());
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,0);
    }

    // SWE surface per column (world Y) -> hydrostatic warm-start + air-gravity gating.
    if(inOn && m_hydro){
        std::vector<float> sf(m_nx*m_nz);
        for(int k=0;k<m_nz;k++) for(int i=0;i<m_nx;i++){
            float wx=m_origin.x()+(i+0.5f)*m_h, wz=m_origin.z()+(k+0.5f)*m_h;
            sf[i+m_nx*k]=m_grid->getHeightAtPosition(wx,wz)+m_swe->getWaterHeight(wx,wz);
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,m_surfBuf);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER,0,GLsizeiptr(sf.size()*sizeof(float)),sf.data());
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,0);
    }

    // 0) clears + cellType = copy of the solid mask (P2G then marks fluid cells)
    static QOpenGLShaderProgram* clr=nullptr;
    if(!clr) clr=makeCompute(":/flip_clear.comp");
    clearInt(clr,ef,m_sumU,nU()); clearInt(clr,ef,m_wU,nU());
    clearInt(clr,ef,m_sumV,nV()); clearInt(clr,ef,m_wV,nV());
    clearInt(clr,ef,m_sumW,nW()); clearInt(clr,ef,m_wW,nW());
    clearInt(clr,ef,m_count,nCells());
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    glBindBuffer(GL_COPY_READ_BUFFER,m_solidMask);
    glBindBuffer(GL_COPY_WRITE_BUFFER,m_cellType);
    ef->glCopyBufferSubData(GL_COPY_READ_BUFFER,GL_COPY_WRITE_BUFFER,0,0,nCells()*sizeof(int));

    // 1) P2G
    m_p2g->bind();
    m_p2g->setUniformValue("nx",m_nx); m_p2g->setUniformValue("ny",m_ny); m_p2g->setUniformValue("nz",m_nz);
    m_p2g->setUniformValue("nP",m_nP); m_p2g->setUniformValue("origin",m_origin); m_p2g->setUniformValue("h",m_h);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,m_posBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m_velBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,m_sumU); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,3,m_wU);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,4,m_sumV); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,5,m_wV);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,6,m_sumW); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,7,m_wW);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,8,m_cellType);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,9,m_count);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,10,m_cBuf);   // APIC: C matrix (read)
    ef->glDispatchCompute(gP,1,1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 2) normalize (u,v,w): vel=sum/weight, orig=vel
    auto normalize=[&](GLuint sum,GLuint w,GLuint vel,GLuint orig,int count){
        m_norm->bind(); m_norm->setUniformValue("faceCount",count);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,sum); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,w);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,vel); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,3,orig);
        ef->glDispatchCompute((count+255)/256,1,1);
    };
    normalize(m_sumU,m_wU,m_velU,m_origU,nU());
    normalize(m_sumV,m_wV,m_velV,m_origV,nV());
    normalize(m_sumW,m_wW,m_velW,m_origW,nW());
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 2b) grid-side gravity on v-faces of the submerged bulk BEFORE projection (hydro mode only).
    if(m_hydro){
        m_gravProg->bind();
        m_gravProg->setUniformValue("nx",m_nx); m_gravProg->setUniformValue("ny",m_ny); m_gravProg->setUniformValue("nz",m_nz);
        m_gravProg->setUniformValue("gdt", -9.81f*dt);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,m_velV); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m_cellType);
        ef->glDispatchCompute((nV()+255)/256,1,1);
        ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    }

    // 3) divergence
    m_diverg->bind();
    m_diverg->setUniformValue("nx",m_nx); m_diverg->setUniformValue("ny",m_ny); m_diverg->setUniformValue("nz",m_nz);
    m_diverg->setUniformValue("h",m_h);
    m_diverg->setUniformValue("ppc",float(m_ppc)); m_diverg->setUniformValue("volStiff",m_volStiff);
    m_diverg->setUniformValue("hydro",m_hydro?1:0);
    m_diverg->setUniformValue("gdt",-9.81f*dt); m_diverg->setUniformValue("originY",m_origin.y());
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,m_velU); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m_velV);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,m_velW); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,3,m_cellType);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,4,m_div);  ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,5,m_p0);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,6,m_count);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,7,m_surfBuf);
    ef->glDispatchCompute(gcx,gcy,m_nz);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 4) Pressure: Red-Black Gauss-Seidel in-place on m_p0 (2 dispatches/sweep: red then black).
    m_jacobi->bind();
    m_jacobi->setUniformValue("nx",m_nx); m_jacobi->setUniformValue("ny",m_ny); m_jacobi->setUniformValue("nz",m_nz);
    m_jacobi->setUniformValue("h",m_h); m_jacobi->setUniformValue("omega",m_sor);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,m_cellType); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m_div);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,m_p0);
    for(int it=0; it<2*m_jacobiIters; ++it){
        m_jacobi->setUniformValue("phase", it&1);
        ef->glDispatchCompute(gcx,gcy,m_nz);
        ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    }
    GLuint pres=m_p0;  // final pressure

    // 5) subtract pressure gradient (u,v,w)
    auto subtract=[&](GLuint vel,int comp,int count){
        m_subtract->bind();
        m_subtract->setUniformValue("nx",m_nx); m_subtract->setUniformValue("ny",m_ny); m_subtract->setUniformValue("nz",m_nz);
        m_subtract->setUniformValue("h",m_h); m_subtract->setUniformValue("comp",comp); m_subtract->setUniformValue("faceCount",count);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,vel); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m_cellType);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,pres);
        ef->glDispatchCompute((count+255)/256,1,1);
    };
    subtract(m_velU,0,nU()); subtract(m_velV,1,nV()); subtract(m_velW,2,nW());
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 5b) Extrapolate the projected velocity into air faces (flood-fill).
    // valid = P2G weight (wU/wV/wW: >0 means fluid face). Provides valid grid velocity just
    // above the surface -> eliminates jitter/sticking in G2P. A few sweeps suffice.
    m_extrap->bind();
    m_extrap->setUniformValue("nx",m_nx); m_extrap->setUniformValue("ny",m_ny); m_extrap->setUniformValue("nz",m_nz);
    auto extrap=[&](GLuint vel,GLuint valid,int comp,int count){
        m_extrap->setUniformValue("comp",comp); m_extrap->setUniformValue("faceCount",count);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,vel); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,valid);
        ef->glDispatchCompute((count+255)/256,1,1);
    };
    for(int s=0;s<m_extrapSweeps;s++){
        extrap(m_velU,m_wU,0,nU()); extrap(m_velV,m_wV,1,nV()); extrap(m_velW,m_wW,2,nW());
        ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    }

    // 6) G2P + gravity + advection
    m_g2p->bind();
    m_g2p->setUniformValue("nx",m_nx); m_g2p->setUniformValue("ny",m_ny); m_g2p->setUniformValue("nz",m_nz);
    m_g2p->setUniformValue("nP",m_nP); m_g2p->setUniformValue("origin",m_origin); m_g2p->setUniformValue("h",m_h);
    m_g2p->setUniformValue("dt",dt); m_g2p->setUniformValue("flipness",m_flipness);
    m_g2p->setUniformValue("gravity",-9.81f); m_g2p->setUniformValue("maxSpeed",m_maxSpeed);
    // SWE wavemaker at the sea-side boundary (velocity inflow + pull toward incident surface).
    m_g2p->setUniformValue("inOn",inOn?1:0); m_g2p->setUniformValue("seaSide",m_seaSide);
    m_g2p->setUniformValue("onshore",m_onshore); m_g2p->setUniformValue("inletBand",m_inletBand);
    m_g2p->setUniformValue("alongLen",m_alongLen);
    m_g2p->setUniformValue("inGain",m_inGain); m_g2p->setUniformValue("inLift",m_inLift);
    m_g2p->setUniformValue("hydro",m_hydro?1:0);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,m_posBuf); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m_velBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,m_velU); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,3,m_origU);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,4,m_velV); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,5,m_origV);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,6,m_velW); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,7,m_origW);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,8,m_groundBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,9,m_inflowBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,10,m_cBuf);   // APIC: C matrix (reconstruct)
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,11,m_surfBuf);// SWE surface Y per column
    ef->glDispatchCompute(gP,1,1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 7) reseeding (every m_reseedEvery steps): move surplus particles to under-populated fluid
    // cells. Uses pcount (m_count) from this step. 4 barrier-separated phases.
    if(m_reseedEvery>0 && (m_stepCount % m_reseedEvery)==0){
        m_reseed->bind();
        m_reseed->setUniformValue("nx",m_nx); m_reseed->setUniformValue("ny",m_ny); m_reseed->setUniformValue("nz",m_nz);
        m_reseed->setUniformValue("nP",m_nP); m_reseed->setUniformValue("origin",m_origin); m_reseed->setUniformValue("h",m_h);
        m_reseed->setUniformValue("cap",m_nP);
        m_reseed->setUniformValue("ppcMin",std::max(1,m_ppc/2)); m_reseed->setUniformValue("ppcMax",2*m_ppc);
        m_reseed->setUniformValue("ppcTarget",m_ppc);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,m_posBuf); ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m_velBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,m_cBuf);   ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,3,m_cellType);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,4,m_count);  ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,5,m_rank);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,6,m_deficit);ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,7,m_surplus);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,8,m_rsCtr);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,9,m_velU);   ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,10,m_velV);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER,11,m_velW);
        const int gCell=(nCells()+255)/256;
        for(int ph=0; ph<4; ++ph){
            m_reseed->setUniformValue("phase",ph);
            ef->glDispatchCompute(ph<=1?gCell:gP,1,1);
            ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        }
    }
    ++m_stepCount;
    ef->glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);

    if(prof){ glFinish(); sacc+=st.nsecsElapsed()/1e6; if(++scnt>=30){
        qDebug()<<"[FLIP] step GPU avg"<<sacc/scnt<<"ms | nP"<<m_nP<<"cells"<<nCells()<<"jacobi"<<m_jacobiIters;
        sacc=0; scnt=0; } }
}

void TallCellFlip::ensureFbo(int w,int h){
    if(m_depthFbo && w==m_fboW && h==m_fboH) return;
    m_fboW=w; m_fboH=h;
    m_halfW=std::max(1,w/2); m_halfH=std::max(1,h/2);   // depth/thickness at half resolution
    const int hw=m_halfW, hh=m_halfH;
    if(!m_depthFbo){ glGenFramebuffers(1,&m_depthFbo); glGenFramebuffers(1,&m_thickFbo); glGenFramebuffers(1,&m_blurFbo);
                     glGenTextures(1,&m_depthTex); glGenTextures(1,&m_thickTex); glGenTextures(1,&m_depth2Tex); glGenRenderbuffers(1,&m_depthRb); }
    auto mkR32=[&](GLuint t){ glBindTexture(GL_TEXTURE_2D,t);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R32F,hw,hh,0,GL_RED,GL_FLOAT,nullptr);
        // LINEAR: smooth upsampling at half-res + smoothed normals in the surfacing pass
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE); };
    mkR32(m_depthTex); mkR32(m_depth2Tex);
    glBindTexture(GL_TEXTURE_2D,m_thickTex);
    glTexImage2D(GL_TEXTURE_2D,0,GL_R16F,hw,hh,0,GL_RED,GL_FLOAT,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glBindRenderbuffer(GL_RENDERBUFFER,m_depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT24,hw,hh);
    glBindFramebuffer(GL_FRAMEBUFFER,m_depthFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,m_depthTex,0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,m_depthRb);
    glBindFramebuffer(GL_FRAMEBUFFER,m_thickFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,m_thickTex,0);
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    glBindTexture(GL_TEXTURE_2D,0);
}

void TallCellFlip::render(const QMatrix4x4& proj,const QMatrix4x4& view,const QVector3D& camPos,
                          GLuint skyboxCubemap,GLuint targetFbo,int vpW,int vpH){
    if(!m_ready || m_nP==0) return;
    QOpenGLExtraFunctions* ef=this;
    static bool prof = qEnvironmentVariable("FLUIDS_FLIP_PROFILE")=="1";
    static QElapsedTimer rt; static double racc=0; static int rcnt=0;
    if(prof){ glFinish(); rt.restart(); }
    ensureFbo(vpW,vpH);
    const float pointScale = proj(1,1) * float(m_halfH);   // sprites in half-res space
    GLenum drawC0 = GL_COLOR_ATTACHMENT0;

    glBindVertexArray(m_renderVAO);
    glEnable(GL_PROGRAM_POINT_SIZE);

    // --- PASS 1: depth (nearest sphere), HALF-RES ---
    glBindFramebuffer(GL_FRAMEBUFFER,m_depthFbo);
    ef->glDrawBuffers(1,&drawC0);
    glViewport(0,0,m_halfW,m_halfH);
    { float far[4]={1e9f,0,0,0}; ef->glClearBufferfv(GL_COLOR,0,far); float one=1.0f; ef->glClearBufferfv(GL_DEPTH,0,&one); }
    glEnable(GL_DEPTH_TEST); glDepthMask(GL_TRUE); glDisable(GL_BLEND);
    m_depthProg->bind();
    m_depthProg->setUniformValue("view",view); m_depthProg->setUniformValue("proj",proj);
    m_depthProg->setUniformValue("pointScale",pointScale); m_depthProg->setUniformValue("radius",m_radius);
    glBindBuffer(GL_ARRAY_BUFFER,m_posBuf);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,4*sizeof(float),(void*)0);
    glDrawArrays(GL_POINTS,0,m_nP);

    // --- PASS 1b: separable bilateral depth blur, half-res, no depth-test.
    // H: depthTex -> depth2Tex; V: depth2Tex -> depthTex (final smoothed depth in depthTex).
    glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE); glDisable(GL_BLEND);
    m_blurProg->bind();
    // narrow-range filter: tight clamp (0.5*radius) flattens per-sphere bumps while preserving
    // real waves (amplitude >> radius); iterated H/V passes widen the smoothing footprint.
    static float smoothD = envF("FLUIDS_FLIP_SMOOTHD", 0.5f);
    static int   blurIters = envI("FLUIDS_FLIP_BLURITERS", 3);
    m_blurProg->setUniformValue("srcDepth",0);
    m_blurProg->setUniformValue("sigmaD", m_radius*smoothD);
    glBindFramebuffer(GL_FRAMEBUFFER,m_blurFbo); glViewport(0,0,m_halfW,m_halfH);
    auto blur=[&](GLuint src,GLuint dst,float dx,float dy){
        ef->glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,dst,0);
        ef->glDrawBuffers(1,&drawC0);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,src);
        m_blurProg->setUniformValue("dir",QVector2D(dx,dy));
        glDrawArrays(GL_TRIANGLES,0,3);
    };
    for(int it=0; it<blurIters; ++it){
        blur(m_depthTex, m_depth2Tex, 1.0f/float(m_halfW), 0.0f);  // H: depthTex -> depth2Tex
        blur(m_depth2Tex, m_depthTex, 0.0f, 1.0f/float(m_halfH));  // V: depth2Tex -> depthTex
    }

    // --- PASS 2: thickness (additive, no depth test), HALF-RES ---
    glBindFramebuffer(GL_FRAMEBUFFER,m_thickFbo);
    ef->glDrawBuffers(1,&drawC0);
    glViewport(0,0,m_halfW,m_halfH);
    { float z[4]={0,0,0,0}; ef->glClearBufferfv(GL_COLOR,0,z); }
    glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE); glEnable(GL_BLEND); glBlendFunc(GL_ONE,GL_ONE);
    m_thickProg->bind();
    m_thickProg->setUniformValue("view",view); m_thickProg->setUniformValue("proj",proj);
    m_thickProg->setUniformValue("pointScale",pointScale); m_thickProg->setUniformValue("radius",m_radius);
    glBindBuffer(GL_ARRAY_BUFFER,m_posBuf);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,4*sizeof(float),(void*)0);
    glDrawArrays(GL_POINTS,0,m_nP);
    glDisableVertexAttribArray(0);

    // --- PASS 3: composite surfacing onto the target FBO ---
    glBindFramebuffer(GL_FRAMEBUFFER,targetFbo);
    glViewport(0,0,vpW,vpH);
    glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    m_surfProg->bind();
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,m_depthTex); m_surfProg->setUniformValue("depthTex",0);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,m_thickTex); m_surfProg->setUniformValue("thickTex",1);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_CUBE_MAP,skyboxCubemap); m_surfProg->setUniformValue("skybox",2);
    m_surfProg->setUniformValue("invView",view.inverted());
    m_surfProg->setUniformValue("camPos",camPos);
    m_surfProg->setUniformValue("proj00",proj(0,0)); m_surfProg->setUniformValue("proj11",proj(1,1));
    m_surfProg->setUniformValue("invRes",QVector2D(1.0f/float(m_halfW),1.0f/float(m_halfH))); // half-res texel size
    glDrawArrays(GL_TRIANGLES,0,3);
    m_surfProg->release();

    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE); glEnable(GL_DEPTH_TEST);

    if(prof){ glFinish(); racc+=rt.nsecsElapsed()/1e6; if(++rcnt>=10){
        qDebug()<<"[FLIP] render avg"<<racc/rcnt<<"ms |"<<vpW<<"x"<<vpH<<"nP"<<m_nP;
        racc=0; rcnt=0; } }
}
