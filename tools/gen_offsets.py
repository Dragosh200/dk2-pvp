"""Generate src/offsets.h from the game's PDB + exe. Re-run after a game update."""
import sys,os
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from disasm import pub,pe,img,md,rf,ad
import bisect
from types_ import IDX,fields
H={'IsAThreat':'?Human_IsAThreat@AI@@','OnDeployFinished':'?OnDeployFinished@GameServer@@','OnClientConnected':'?Net_OnClientConnected@GameServer@@',
   'Evaluate':'?Evaluate@Scenario_Server@@','TakeDamage':'?TakeDamage@Human_Server@@','Die':'?Die@Human_Server@@',
   'FriendliesInLOF':'?Human_HasFriendliesInLOF@AI@@','BulletFilter':'?FilterOutBallisticCollisions@Ballistics@@',
   'UpdateEnemyTarget':'?Human_UpdateEnemyTarget@AI@@','TryShooting':'?Human_TryShootingFirearm@AI@@','TargetState':'?GetTargetState@sFirearmTarget@AI@@',
   'SendClientUpdate':'?Net_SendClientUpdate@GameServer@@','WriteDelta':'?WriteDeltaSnapshot@Snapshot@@','LoadPlan':'?LoadPlan@GameServer@@','MeleeAttack':'?ProcessCmdMeleeAttack@Human_Server@@','HiddenInFog':'?IsHiddenInFog@Entity_Server@@',
   'SerializeCommands':'?Net_SerializeAndClearCommands@GameCommon@@',
   'AddUnreliableEvent':'?Net_AddUnreliableEvent@Entity_Common@@','SendNetShoot':'?SendNetShootEvent@Firearm@@','EmitAudible':'?EmitAudible@AI@@',
   'EvaluateWinLose':'?EvaluateWinLoseConditions@GameServer@@','AddNetCmd':'?Net_AddNetworkCommand@GameServer@@',
   'DeployHuman':'?Deploy@Human_Server@@','DeployUpdate':'?Deploy_Update@GameGUI@@','GetText':'?GetTextForId@Loca@@YAPEBDPEBD_N1@Z','ClientMapEnd':'?OnMapEnd@GameClient@@'}
G={'pGameCommon':'?g_pGameCommon@@','pGameServer':'?g_pGameServer@@','HumanType':'?Type@Human_Server@@','HumanTemplateType':'?Type@Human_Template@@','pGameClient':'?g_pGameClient@@',
   'ActionWPType':'?Type@ActionWP_Server@@','MaxEntitiesBits':'?MAX_ENTITIES_BITS@@3HB','EvBits':'?EV_BITS@Entity_Common@@2HB','DeleteArray':'??_V@YAXPEAX@Z',
   'ReadBits':'?ReadBits@BitPacker@@QEBAHH@Z','Undeploy':'?Undeploy@sDeploySlot@GameGUI@@','DeploySlotType':'?Type@DeploySlot_Server@@','DeploySlotClientType':'?Type@DeploySlot_Client@@','DeploySlots':'?typeList@DeploySlot_Server@@','AddReliableEvent':'?Net_AddReliableEvent@Entity_Common@@','ReadFloatCompressed':'?ReadFloatCompressed@BitPacker@@','WriteUnitQuat':'?WriteUnitQuatCompressed@BitPacker@@','WriteBytes':'?WriteBytes@BitPacker@@QEAAXPEBXH@Z','WriteBits':'?WriteBits@BitPacker@@QEAAXHH@Z','WriteFloatCompressed':'?WriteFloatCompressed@BitPacker@@','WriteMapCoords':'?WriteCompressedMapCoords@GameCommon@@QEBAXAEAVBitPacker@@AEBVVector3@@@Z'}
F=[('Entity_Common','m_origin'),('Entity_Common','m_scale'),('Entity_Common','m_boundingCircleRadius'),('Human_Server','m_entitiesInView'),('GameServer','m_isCampaignMap'),('Entity_Common::Damage','pOwner'),
   ('Entity_Common','m_health'),('Entity_Common','m_id'),('Human_Server','m_humanType'),('Human_Server','m_ownerMask'),('Human_Server','m_isControlable'),
   ('Human_Server','m_pBrain'),('AI::Brain','m_eBrainType'),('GameCommon','m_entityPool'),('GameCommon','m_gameTime'),('GameServer','m_clients'),
   ('sClient','index'),('sClient','name'),('Entity_Common','m_pTemplate'),('DeploySlot_Server','linkType'),('DeploySlot_Server','m_ownerMask'),('DeploySlot_Server','m_deployedSize'),('DeploySlot_Client','m_ownerMask'),('DeploySlot_Client','m_pTrooper'),('DeploySlot_Template','constraints'),('Entity_Client','m_bHiddenInFOW'),('GameGUI','m_deploySlots'),('GameGUI::sDeploySlot','pUI'),('GUI::Item','m_hidden'),('GameGUI::sDeploySlot','pDeployedLink'),('GameGUI::sDeploySlot','isMapSlot'),('GameGUI::sDeploySlot','map'),('Human_Server','m_pEquippedItem'),('Human_Server','m_roe'),('GameServer','m_snapshots'),('AI::BrainPlayer','m_currentTarget'),('AI::sFirearmTarget','state'),('AI::sFirearmTarget::sState','los'),('AI::sLOS','state'),('AI::sLOS','pFirstSolid'),('Human_Client','m_ownerMask'),('GameClient','m_server'),('GameClient::Server','clientIndex'),('Snapshot','entities'),('Snapshot::sEntityState','flags'),('Snapshot::sEntityState','dataSize'),('Snapshot::sEntityState','data'),('sClient','state'),
   ('ActionWP_Server','m_action'),('sActionWP','ownerId'),('sClient','outgoingCommands'),('GameCommon','m_commandPool'),
   ('sNetworkCommand','type'),('sNetworkCommand','pCustomData'),('sNetworkCommand','stream'),('sNetworkCommand','refcnt'),
   ('BitPacker','m_pData'),('BitPacker','m_dataSize'),('BitPacker','m_cursor'),('BitPacker','m_bitCursor'),('BitPacker','m_accumulator'),
   ('Equipment','m_pTemplate'),('Equipment','m_ownerId'),('Equipment_Template','name'),('HashedString','m_hash'),('AI::sAwarenessEvent','emitter'),('AI::sAwarenessEvent','location'),('GameCommon','m_pMap'),('Map','m_widthMeters'),('Map','m_heightMeters'),
   ('GameCommon','m_gameState'),('GameCommon','m_gameFlags'),('GameCommon','m_mapStats'),('MapStats','stats'),('MapStats','humanStats'),('GameServer','m_forceFinishMap'),('GameClient','m_mapEndReason')]
SIZES=['sClient','Snapshot','Snapshot::sEntityState','MapStats::HumanStats']
# Direct fire in PvP: shooter of every hitscan shot, sniper commands, suppression and damage reactions by owner.
H['SniperEvent']='?Net_ReceiveEvent@SniperPosition_Server@@'
G['SniperType']='?Type@SniperPosition_Server@@'
F+=[('Firearm','m_ownerHumanType'),('Human_Server','m_suppressionAmount'),
    ('Entity_Common::Damage','damage'),('Entity_Common::Damage','type'),('Entity_Common::Damage','ap'),('Entity_Common::Damage','pWeapon'),
    ('Entity_Common::Damage','stunTime'),('Entity_Common::Damage','burnTime'),('Entity_Common::Damage','radius'),
    ('Entity_Common::Damage','flag_critHit'),('Entity_Common::Damage','flag_armorHit')]
# NPC mode: a player takes over the map's enemies.
H['ClientNewState']='?OnNewStateReceived@Human_Client@@'
G.update({'BrainPlayerVT':'??_7BrainPlayer@AI@@6B@','BrainCtor':'??0Brain@AI@@QEAA@PEAVHuman_Server@@@Z','FirearmTargetCtor':'??0sFirearmTarget@AI@@QEAA@XZ','OperatorNew':'??2@YAPEAX_K@Z'})
F+=[('Human_Server','m_waypoints'),('Waypoints','m_bLoopable'),('Waypoints','m_iCurrentIndex'),('Waypoints','m_waitTime'),('Waypoints','m_vPoints'),('Waypoints','m_vParams'),
    ('Human_Server','m_inventory'),('Human_Server','m_isSurrendered'),('Human_Server','m_isArrested'),('Entity_Server','m_fogVisibility'),('Equipment_Template','type'),
    ('Human_Template','type'),('Human_Client','m_isControlable'),('sHumanState','controlable')]
H['SniperSees']='?OnVisEntityInView@SniperPosition_Server@@'
G.update({'InteractStop':'?CmdInteractStop@Human_Server@@','ReadyFirearm':'?Human_ReadyFirearm@AI@@'})
F+=[('Human_Server','m_interactionEntityID')]
# Mode buttons: two GUI items made from XML with the game's own loader, inside the deploy screen's #HUD_Deploy.
H['ButtonUp']='?OnCursorUp@Button@GUI@@'
G.update({'XmlCtor':'??0XMLDocument@tinyxml2@@QEAA@_NW4Whitespace@1@@Z','XmlDtor':'??1XMLDocument@tinyxml2@@UEAA@XZ','XmlLoad':'?SetContentsAndLoadFromMem@XMLDocument@tinyxml2@@','MergeItems':'?MergeItems_Recursive@GUIManager@@',
          'MapToGUI':'?ConvertMapToGUICoords@GameGUI@@','SetLocalOrigin':'?SetLocalOrigin@Item@GUI@@','FindItem':'?FindItemByName@GUIManager@@','FindChild':'?FindChild@Item@GUI@@QEAAPEAV12@AEBVHashedString@@@Z','ButtonText':'?ChangeText@Button@GUI@@','OperatorNewArray':'??_U@YAPEAX_K@Z'})
F+=[('GUI::Item','m_children'),('GUI::Button','m_hasFocus'),('GUI::Item','m_globalOrigin')]
# The PvP setup panel and moving start areas: cursor, colours, the deploy screen's copy of a slot's position, the pathfinder's cells.
G.update({'GUIToMap':'?ConvertGUIToMapCoords@GameGUI@@','pGUIManager':'?g_pGUIManager@@','StaticTextSet':'?ChangeText@StaticText@GUI@@QEAA_NPEBD@Z'})
F+=[('GUIManager','m_width'),('GUIManager','m_height'),('GUIManager','m_cursor'),('GUI::Button','m_pStaticText'),('GUI::Button','m_renderObjects'),('GUI::StaticImage','m_renderObject'),('RenderObject2D','quad'),
    ('Render::Vertex3D','color'),('GUI::StaticText','m_textRenderObject'),('GUI::sTextRenderObject','color'),('DeploySlot_Server','m_deployed'),
    ('Pathfinder','m_width'),('Pathfinder','m_height'),('Pathfinder','m_cellFlags')]
SIZES+=['RenderObject2D','Render::Vertex3D']
_s='GameGUI::sDeploySlot::<unnamed-tag>::<unnamed-type-map>'; assert [x[1] for x in fields(IDX[_s][1]) if x[0]=='m' and x[2] in('entityId','origin')]==[0,4]   # OFF_GameGUI_sDeploySlot_map: id, then the position
SIZES+=['tinyxml2::XMLDocument']
G.update({'PickupList':'?typeList@EquipmentPickup_Server@@','PickupType':'?Type@EquipmentPickup_Server@@','CanSee2D':'?Human_CanSee2D@AI@@','QueueCommand':'?CreateQueueCommand@Human_Server@@',
          'CmdPickup':'?ProcessCmdPickupEquipment@Human_Server@@','CmdMovementToggle':'?ProcessCmdMovementToggle@Human_Server@@'})
F+=[('EquipmentPickup_Server','linkType'),('EquipmentPickup_Server','m_claimedByEntity'),('EquipmentPickup_Server','m_claimedAtTime'),('Entity_Common','m_flags'),('Human_Server','m_moveFlags'),
    ('Human_Server::sCommand','i1'),('Human_Server::sCommand','target')]
_c={x[2]:x[1] for x in fields(IDX['eHumanCommand'][1]) if x[0]=='e'}; assert (_c['HUMAN_CMD_PICKUP_EQUIPMENT'],_c['HUMAN_CMD_MOVEMENT_TOGGLE'])==(9,17)
G.update({'SniperList':'?typeList@SniperPosition_Server@@','SniperClientList':'?typeList@SniperPosition_Client@@','CreatePathGeometry':'?CreatePathGeometry@GameRenderer@@','WaypointsResize':'?Resize@Waypoints@@','ColoredPaths':'?s_coloredPathsCounter@Human_Client@@'})
F+=[('Human_Client','m_path'),('Human_Client','m_pathBranch'),('Human_Client','m_assignedColorIndex'),('Path','m_maxPoints'),('Path','m_waypointsRenderObject'),
    ('SniperPosition_Server','linkType'),('SniperPosition_Server','m_badguysInView'),('SniperPosition_Client','linkType'),('Human_Server','m_isSpotted')]
G['ListReserve']='?Reserve@?$List@I@@QEAAXH@Z'
F+=[('AI::BrainPlayer','m_roeShootAllowTarget')]
assert [x[1] for x in fields(IDX['ROE'][1]) if x[2]=='silent']==[0]
SIZES+=['AI::BrainPlayer','Human_Template','sHumanState','Inventory_Server']
# Bot: the AI's own navigation (paths, doors) for the troops of a player who is not there, and copies of the host's troops for it.
G.update({'GotoSetDestination':'?SetDestination@sGoto@AI@@','GotoUpdate':'?UpdatePathOrStatus@sGoto@AI@@','GotoStop':'?StopMoving@sGoto@AI@@','CreateRuntimeEntity':'?CreateRuntimeEntity@GameServer@@'})
F+=[('Entity_Common','m_forward'),('Entity_Common','m_quatRotation'),('Entity_Template','nameHash'),('AI::sAwarenessEvent','radius'),
    ('AI::sGoto','pHuman'),('AI::sGoto','lastClearCheckMS'),('AI::sGoto','waitStartTimeMS'),('AI::sGoto','status'),('AI::sGoto','isMoving'),('AI::sGoto','stoppedThisFrame'),('AI::sGoto','closeOpenedDoors'),('AI::sGoto','canOpenLockedDoors'),('AI::sGoto','canKickDoorsOpen')]
SIZES+=['AI::sGoto']
# Bot equipment: the commands ActionWP_Server queues for a player's grenade, charge and door actions. ProjectileHit: a grenade that
# spares its own side (friendlyFire=false: flashbangs) also spares every other player's troops, they are of one type.
G.update({'CmdItemEquip':'?ProcessCmdItemEquip@Human_Server@@','CmdGrenadeThrow':'?ProcessCmdGrenadeThrow@Human_Server@@','CmdPlantExplosives':'?ProcessCmdPlantExplosives@Human_Server@@','CmdQueueDoorOpen':'?CmdQueueDoorOpen@Human_Server@@','CmdSuppressArea':'?CmdSuppressArea@Human_Server@@','FindCommand':'?TryFindQueuedCommand@Human_Server@@','RemoveCommand':'?RemoveQueuedCommand@Human_Server@@',
          'DetonateCharge':'?Detonate@ExplosiveCharge_Server@@','ChargeType':'?Type@ExplosiveCharge_Server@@','WallType':'?Type@Wall_Server@@','DoorType':'?Type@Door_Server@@','DoorList':'?typeList@Door_Server@@','ProjectileList':'?typeList@Projectile_Server@@',
          'SetTransform':'?SetTransform@Entity_Common@@QEAAXAEBVVector3@@AEBVMatrix3@@','AddTarget':'?AddTarget@Entity_Common@@','MatrixFromForward':'??$Matrix_FromForward@VMatrix3@@@@YA?AVMatrix3@@AEBVVector3@@@Z','EquipmentBindings':'?GetEquipmentBindings@ObjectLibrary@@','pObjectLibrary':'?g_pObjectLibrary@@','GetLOS':'?Human_GetLOS@AI@@','CanBeAt':'?Human_CanBeAtLocation@AI@@'})
F+=[('Entity_Common','m_collisionEntityIndex'),('Door_Server','linkType'),('Door_Server','m_eDoorState'),('Door_Server','m_bLocked'),('Projectile_Server','linkType'),('Projectile_Server','m_ownerId'),('ExplosiveCharge_Server','m_pOwner'),('ExplosiveCharge_Server','m_pEquipment'),('ExplosiveCharge_Server','m_ready'),
    ('Entity_Common','m_min'),('Entity_Common','m_max'),('Entity_Common','m_minWorld'),('Entity_Common','m_maxWorld'),('Entity_Common','m_left'),('Equipment','m_quantity'),('EqpGrenade_Template','projectileParams'),('EqpExplosiveCharge_Template','body'),
    ('ProjectileParams','effectRanges'),('ProjectileParams','numEffectRanges'),('ProjectileParams','friendlyFire'),('ProjectileParams::sEffectRange','radiusMeters'),('ProjectileParams::sEffectRange','stun'),('ProjectileParams::sEffectRange','damage'),('ProjectileParams::sEffectRange','smoke'),('ProjectileParams::sEffectRange','fire'),
    ('Human_Server','m_commandsQueue'),('StaticQueue<Human_Server::sCommand,32>','head'),('StaticQueue<Human_Server::sCommand,32>','tail'),('Human_Server::sCommand','f1'),('Human_Server::sCommand','v1'),('Human_Server::sCommand','v2'),('Human_Server::sCommand','inventoryItem')]
SIZES+=['ProjectileParams','ProjectileParams::sEffectRange']
G.update({'CmdLookInDirection':'?CmdLookInDirection@Human_Server@@','CmdDoorBreach':'?ProcessCmdDoorBreach@Human_Server@@'})
G.update({'LineHitsAny':'?LineHitsAny@Pathfinder@@'})
F+=[('GameCommon','m_pPathfinder'),('Human_Server','m_fovParams'),('sFOV_Template','degrees'),('sFOV_Template','distance'),('AI::sGoto','walkSpeed'),('Human_Server','m_lookDirection'),('Human_Server','m_stunnedUntil')]
assert _c['HUMAN_CMD_BREACH_DOOR']==12
assert (_c['HUMAN_CMD_EQUIP_ITEM'],_c['HUMAN_CMD_THROW_GRENADE'],_c['HUMAN_CMD_PLANT_EXPLOSIVES'])==(0,2,11)
_q={x[2]:x[1] for x in fields(IDX['EquipmentType::eType'][1]) if x[0]=='e'}; assert (_q['FIREARM'],_q['GRENADE'],_q['EXPLOSIVE_CHARGE'])==(0,3,5)
_d={x[2]:x[1] for x in fields(IDX['Door_Server::EDoorState'][1]) if x[0]=='e'}; assert (_d['DOOR_STATE_CLOSED'],_d['DOOR_STATE_CLOSING'])==(1,3)
def one(p):
    r=[a for n,a in pub.items() if n.startswith(p)]; assert len(r)==1,(p,r); return r[0]
o=['// Generated by tools/gen_offsets.py - do not edit','#pragma once','#include <cstdint>',
   'constexpr uint32_t GAME_TIMESTAMP=%#x;'%pe.FILE_HEADER.TimeDateStamp]
for k,p in H.items():
    r=one(p); n=0
    for i in md.disasm(bytes(img[r:r+32]),r):
        assert 'rip' not in i.op_str and not i.mnemonic.startswith(('j','call')),(k,i)
        n+=i.size
        if n>=5: break
    # AddNetCmd is a raw patch whose stub runs these bytes elsewhere and uses rax/r10 before them: keep it exact.
    assert k!='AddNetCmd' or bytes(img[r:r+n])==bytes.fromhex('405341544156'),(k,bytes(img[r:r+n]).hex())
    o.append('constexpr uint32_t RVA_%s=%#x; constexpr uint8_t SIG_%s[]={%s};'%(k,r,k,','.join('0x%02x'%b for b in img[r:r+n])))
# Mid-function patch in the server vision loop: "same human type -> maybe skip this pair".
fv=one('?Update@FieldOfView_Server@@'); b=bytes(img[fv:ad[bisect.bisect_right(ad,fv)]])
# Pair (rsi, rbx), both GOODGUYs so far: cmp [rbp+rdi+58h],ecx ; jne diff ; cmp [rsi+m_isControlable],cl ; je diff ; cmp [rbx+m_isControlable],cl
k=b.find(bytes.fromhex('394c3d5875')); fov=fv+k; assert k>0 and b.find(bytes.fromhex('394c3d5875'),k+1)<0
assert b[k+6:k+12]==bytes.fromhex('388e20150000') and b[k+12]==0x74 and b[k+14:k+20]==bytes.fromhex('388b20150000'),b[k:k+20].hex()
b=b[k:k+6]
o.append('constexpr uint32_t RVA_FovPair=%#x; constexpr uint8_t SIG_FovPair[]={%s};'%(fov,','.join('0x%02x'%x for x in b)))
o.append('constexpr uint32_t RVA_FovPairNext=%#x; constexpr uint32_t RVA_FovPairDiff=%#x;'%(fov+6,fov+6+b[5]))
# Unnamed hitscan filter that Firearm::Fire passes to the raycast (friendly-fire table lookup).
import struct
fire=one('?Fire@Firearm@@QEAA_NAEBVVector3'); flt=None
for i in md.disasm(bytes(img[fire:fire+0x600]),fire):
    if i.mnemonic=='lea' and i.op_str.startswith('rdi, [rip'):
        flt=i.address+i.size+struct.unpack('<i',bytes(img[i.address+3:i.address+7]))[0]; break
assert flt and bytes(img[flt:flt+5])==bytes.fromhex('48895c2408'),hex(flt or 0)
o.append('constexpr uint32_t RVA_ShotFilter=%#x; constexpr uint8_t SIG_ShotFilter[]={%s};'%(flt,','.join('0x%02x'%x for x in img[flt:flt+5])))
# Mid-function patch in Human_Client::Update: "GOODGUY and controllable -> compute the full FOV" (which also
# lights up the fog of war). In PvP, opposing troops skip it like enemies do.
hcu=one('?Update@Human_Client@@UEAAXH@Z'); hb=bytes(img[hcu:hcu+0x1000])
k=hb.find(bytes.fromhex('8d0c1083f90275')); assert k>0 and hb.find(bytes.fromhex('8d0c1083f90275'),k+1)<0 and 0<hb[k+7]<0x80
assert hb[k+8+hb[k+7]:k+8+hb[k+7]+3]==bytes.fromhex('413bce')     # other: cmp ecx,r14d (= 1)
cf=hcu+k
z=hb.find(bytes.fromhex('4488a728040000eb')); assert z>0 and hb.find(bytes.fromhex('4488a728040000eb'),z+1)<0
o.append('constexpr uint32_t RVA_ClientFov=%#x; constexpr uint8_t SIG_ClientFov[]={%s};'%(cf,','.join('0x%02x'%x for x in img[cf:cf+8])))
o.append('constexpr uint32_t RVA_ClientFovFull=%#x; constexpr uint32_t RVA_ClientFovOther=%#x; constexpr uint32_t RVA_ClientFovNone=%#x;'%(cf+8,cf+8+hb[k+7],hcu+z))
# --- Direct fire in PvP (mid-function patches; every byte they rely on is checked here).
def off(c,m):
    v=[x[1] for x in fields(IDX[c][1]) if x[0]=='m' and x[2]==m]; assert len(v)==1,(c,m); return v[0]
def body(a): return bytes(img[a:ad[bisect.bisect_right(ad,a)]])    # up to the next public symbol
def uniq(buf,pat):
    k=buf.find(pat); assert k>=0 and buf.find(pat,k+1)<0,pat.hex(); return k
def rel8(a): assert 0x70<=img[a]<0x80 or img[a]==0xeb,hex(a); return a+2+struct.unpack('<b',bytes(img[a+1:a+2]))[0]
def rel32(a): assert img[a]==0x0f and 0x80<=img[a+1]<0x90,hex(a); return a+6+struct.unpack('<i',bytes(img[a+2:a+6]))[0]
def nojumpinto(f,a,l):     # a patch replaces l bytes at a with jmp+nops: no branch of f may land inside them
    for i in md.disasm(body(f),f):
        if (i.mnemonic.startswith('j') or i.mnemonic=='call') and i.operands and i.operands[0].type==2:
            assert not a<i.operands[0].imm<a+l,(hex(i.address),hex(a))
def sig(n,a,l): o.append('constexpr uint32_t RVA_%s=%#x; constexpr uint8_t SIG_%s[]={%s};'%(n,a,n,','.join('0x%02x'%x for x in img[a:a+l])))
def rvas(**kw): o.append(' '.join('constexpr uint32_t RVA_%s=%#x;'%(k,v) for k,v in kw.items()))
fb=body(fire); ty,oid=off('Firearm','m_ownerHumanType'),off('Equipment','m_ownerId'); assert ty<0x80 and oid<0x80
# Prologue: rcx (this) kept at [rsp+0x50], the owner entity g_pGameServer->m_entityPool[m_ownerId] in r12 and at [rbp+0].
uniq(fb[:0x70],bytes.fromhex('48894c2450')); uniq(fb[:0x70],bytes([0x8b,0x49,oid])+bytes.fromhex('4c8bea'))   # mov [rsp+50h],rcx ; mov ecx,[rcx+m_ownerId] ; mov r13,rdx
pool=off('GameCommon','m_entityPool'); uniq(fb[:0x80],bytes.fromhex('4c8ba4c8')+struct.pack('<I',pool)) # mov r12,[rax+rcx*8+pool]
uniq(fb,bytes.fromhex('4c896500')); uniq(fb,bytes.fromhex('4c8b6500'))                   # mov [rbp],r12 ; and read back after the near-miss loop
o.append('constexpr uint8_t FIRE_OWNER_SLOT=0x00;')
# Hitscan raycast: user value for the filter = (int64)m_ownerHumanType (movsxd rax,[rbx+ty] ; mov [rbp-0x30],rax),
# with rbx = this. Patched to also carry m_ownerId+1 in the high dword (the filter itself reads only the low one).
k=uniq(fb,bytes([0x48,0x63,0x43,ty])+bytes.fromhex('488945d0'))
assert fb[k-0x5f:k-0x5a]==bytes.fromhex('488b5c2450'),fb[k-0x5f:k-0x5a].hex()              # mov rbx,[rsp+0x50]
assert fb.find(bytes.fromhex('48897dc8'),k)-k<0x40 and fb.find(bytes.fromhex('488d55a0e8'),k)-k<0x400 # filter fn, params, raycast
nojumpinto(fire,fire+k,8); sig('ShotUserdata',fire+k,8); rvas(ShotUserdataNext=fire+k+8)
# Near-miss suppression after each bullet, for every human in rax: a shooter that is not a BADGUY suppresses only BADGUYs
# (cmp ecx,1 ; jne skip ; jmp suppress).
k=uniq(fb,bytes.fromhex('8b883801000083fa01740b83f9010f85')); nm=fire+k+11; assert img[nm+9]==0xeb
nojumpinto(fire,nm,9); sig('NearMiss',nm,9); rvas(NearMissSkip=rel32(nm+3),NearMissHit=rel8(nm+9))
# Human_Server::TakeDamage, this = r14 for the whole function.
td=one('?TakeDamage@Human_Server@@'); tb=body(td); uniq(tb[:0x30],bytes.fromhex('4c8bfa4c8bf1'))
# "A friend was hit" suppression for every human in rax near a victim that is not a BADGUY: all but BADGUYs (cmp ecx,1 ; je skip).
k=uniq(tb,bytes.fromhex('8b88380100004183fb0175')); fh=rel8(td+k+10); assert bytes(img[fh:fh+4])==bytes.fromhex('83f90174')
nojumpinto(td,fh,5); sig('FriendHit',fh,5); rvas(FriendHitSkip=rel8(fh+3),FriendHitApply=fh+5)
# The victim's AI gets SELF_TOOK_DAMAGE only if table[attacker type][victim type] says hostile (cmp byte [rdx+rax],r12b ; je friendly); the attacker is rdi.
k=uniq(tb,bytes.fromhex('4863873801000049638e38010000488d14804803d1488d05')); hr=td+k+0x1c
assert bytes(img[hr:hr+5])==bytes.fromhex('4438240274')
nojumpinto(td,hr,6); sig('HitReaction',hr,6); rvas(HitReactionHostile=hr+6,HitReactionFriendly=rel8(hr+4))
# Human_Server::ProcessCmdAreaSuppression (this = rbx): a visible human rdi of the shooter's own type inside the cone stops the
# suppressive fire (mov eax,[rdi+0x138] ; cmp [rbx+0x138],eax ; jne next-human).
asf=one('?ProcessCmdAreaSuppression@Human_Server@@'); ab=body(asf); uniq(ab[:0x30],bytes.fromhex('488bd9'))
k=uniq(ab,bytes.fromhex('8b87380100003983380100000f85')); sb=asf+k+6
nojumpinto(asf,sb,12); sig('SuppressBlock',sb,12); rvas(SuppressBlockSkip=rel32(sb+6),SuppressBlockCheck=sb+12)
# --- Human_Server::CmdKnockback (this = rbx, r13d = 0): a GOODGUY is stunned but not pushed (cmp [rbx+138h],r13d ; je done).
kb=one('?CmdKnockback@Human_Server@@'); b=body(kb); uniq(b[:0x40],bytes.fromhex('488bd9')); uniq(b[:0x40],bytes.fromhex('4533ed'))
k=uniq(b,bytes.fromhex('4439ab380100000f84')); kp=kb+k
nojumpinto(kb,kp,13); sig('Knockback',kp,13); rvas(KnockbackPush=kp+13,KnockbackDone=rel32(kp+7))
# --- Commands from clients. GameServer::Net_OnClientCommand: r13d = sender's mask in the CCMD_ENTITY_EVENT branch, where
# entity rcx gets event r8d (mov rax,[rcx] ; mov edx,r13d ... call [[rcx]+30h] ; jmp done).
occ=one('?Net_OnClientCommand@GameServer@@'); cb=body(occ)
assert cb[:7]==bytes.fromhex('40555356574154'),cb[:7].hex(); sig('ClientCommand',occ,7); nojumpinto(occ,occ,7)
k=uniq(cb,bytes.fromhex('488b01418bd5448b4c24444c89742420488b4030ff15')); ce=occ+k; assert cb[k+26]==0xe9   # event r8d
nojumpinto(occ,ce,6); sig('ClientEvent',ce,6); rvas(ClientEventNext=ce+6,ClientEventDone=ce+31+struct.unpack('<i',bytes(img[ce+27:ce+31]))[0])
# --- Entry of GameClient::Net_AddNetworkCommand (push rbx, rsi, rdi, r14): every command this PC sends to the server.
cac=one('?Net_AddNetworkCommand@GameClient@@'); assert body(cac)[:6]==bytes.fromhex('405356574156'); nojumpinto(cac,cac,6); sig('ClientAddCmd',cac,6)
mx=body(one('?MergeItemsFromXML@GUIManager@@')); uniq(mx,bytes.fromhex('488b5a38')); uniq(mx,bytes.fromhex('488d5648'))   # first child node at +38h, Item::m_children at +48h
# --- The "ready" button is GameClient::TogglePlayPause, which holds its own inlined copy of OnDeployRequest (that function itself
# only runs for maps without deploy slots): with no troop placed (test r14d,r14d ; jne send) it only plays a sound.
dr=one('?TogglePlayPause@GameClient@@'); b=body(dr); k=uniq(b,bytes.fromhex('4585f60f85')); snd=rel32(dr+k+3)
assert b[:9]==bytes.fromhex('40574881ec80000000'),b[:9].hex()      # rsp is 16-aligned in the body
uniq(b[snd-dr:snd-dr+0x20],bytes.fromhex('41b80c000000'))                                   # CCMD_REQUEST_DEPLOY_FINISHED
nojumpinto(dr,dr+k,9); sig('EmptyDeploy',dr+k,9); rvas(EmptyDeploySend=snd,EmptyDeployRefuse=dr+k+9)
# --- Entry of GameClient::Net_ProcessCommand(this, eServerCommand, sequence, BitPacker const&, map load index).
spc=one('?Net_ProcessCommand@GameClient@@'); assert body(spc)[:5]==bytes.fromhex('4055535657'); nojumpinto(spc,spc,5); sig('ServerCommand',spc,5)
_s={x[2]:x[1] for x in fields(IDX['eServerCommand'][1]) if x[0]=='e'}; assert _s['SCMD_CHAT_MSG']==11
# --- AI::BrainPlayer as Human_Server::Init builds it: the fields hNewPlayerBrain fills in, checked here.
hi=body(one('?Init@Human_Server@@')); uniq(hi,bytes.fromhex('c74338'+'6079feff'+'c7433c'+'6079feff'+'c74340'+'f0d8ffff'))
uniq(hi,bytes.fromhex('c7431002000000488'+'99ec0140000'))
assert IDX['AI::BrainPlayer'][2]==0x158 and [off('AI::BrainPlayer',m) for m in('m_lastThreatYell','m_recentThreats','m_unawareBonusUntil')]==[0x38,0x138,0x154]
# --- The path a troop is commanded with exists only for GOODGUY templates: Human_Client::Init makes it (mov edx,7400 ;
# mov [rbx+m_path.m_maxPoints],7400 ... mov [rbx+m_pathBranch.m_maxPoints],1850). MakePath does the same later.
ci=body(one('?Init@Human_Client@@UEAAXXZ')); mp=off('Path','m_maxPoints')
uniq(ci,bytes.fromhex('c783')+struct.pack('<II',off('Human_Client','m_path')+mp,7400)); uniq(ci,bytes.fromhex('c783')+struct.pack('<II',off('Human_Client','m_pathBranch')+mp,1850))
# --- FieldOfView_Server::Update, the part for snipers and cameras. Its local array (rbp+50h, ebx entries of 30h bytes: entity,
# type at +8) feeds the list of possible targets, without the GOODGUYs; then a GOODGUY rax is skipped again for a sniper.
fu=one('?Update@FieldOfView_Server@@'); b=body(fu)
uniq(b,bytes.fromhex('894cfd58')); uniq(b,bytes.fromhex('48895cfd50'))   # how the array is filled: type, entity
k=uniq(b,bytes.fromhex('448b6c24544585ed0f84')); assert b[k+14:k+19]==bytes.fromhex('33d283fb04'); sp=fu+k   # xor edx,edx ; cmp ebx,4
nojumpinto(fu,sp,8); sig('SniperPool',sp,8); rvas(SniperPoolNext=sp+8)
k=uniq(b,bytes.fromhex('83b838010000000f84')); assert b[k+13]==0xeb; sg=fu+k
nojumpinto(fu,sg,13); sig('SniperGate',sg,13); rvas(SniperGateLook=rel8(sg+13),SniperGateSkip=rel32(sg+7))
# --- ProjectileDetonationHit has five parameters, too many for a hook, so its test is patched: cmp [rbx+friendlyFire],r12b (= 0) ; jne works-on-all,
# before the table thrower type rdi x victim type r14 decides (both null when they are no humans).
ph=one('?ProjectileDetonationHit@@'); b=body(ph); k=uniq(b,bytes.fromhex('4438a3')+struct.pack('<I',off('ProjectileParams','friendlyFire'))+bytes.fromhex('75')); sf=ph+k
assert b[:0x20].hex().startswith('488bc4'+'55535657'+'4154415541564157') and bytes(img[sf+9:sf+14])==bytes.fromhex('4885ff744d'),b[:0x20].hex()      # 8 pushes, then rsp is 16-aligned
uniq(b[:0x30],bytes.fromhex('4881ec08020000')); uniq(b[:k],bytes.fromhex('4533e4')); uniq(b[:k],bytes.fromhex('498bfc')); uniq(b[:k],bytes.fromhex('4d8bf4'))    # rdi, r14 = 0 when not human
nojumpinto(ph,sf,9); sig('SpareOwn',sf,9); rvas(SpareOwnHit=rel8(sf+7),SpareOwnNext=sf+9)
# --- AI::sGoto as Human_Server::Init sets it up inside a BrainNPC (rbx+78h), and how the server creates a deployed troop:
# CreateRuntimeEntity(template name), owner, Init (vtable 38h), Deploy, PostInit (vtable 60h).
assert IDX['AI::sGoto'][2]==0x50 and off('AI::BrainNPC','m_movement')==0x78
uniq(hi,bytes.fromhex('48c783ac000000'+'78ecffff')); uniq(hi,bytes.fromhex('c783c000000000000100'+'66c783c40000000101')); uniq(hi,bytes.fromhex('c683c600000001'))
_g={x[2]:x[1] for x in fields(IDX['AI::sGoto::eStatus'][1]) if x[0]=='e'}; assert (_g['UNREACHABLE_TARGET'],_g['STOPPED_NEAR_TARGET'])==(1,2)
lk=body(one('?CmdLookInDirection@Human_Server@@')); uniq(lk,bytes.fromhex('8b81')+struct.pack('<I',off('Human_Server','m_moveFlags'))); uniq(lk,bytes.fromhex('f20f1081')+struct.pack('<I',off('Human_Server','m_lookDirection')+12)); uniq(lk,bytes.fromhex('4881c1')+struct.pack('<I',off('Human_Server','m_lookDirection')+24))   # now at +12, wanted at +24
nd=body(one('?Net_OnDeployFinishedCommand@GameServer@@')); uniq(nd,bytes.fromhex('488b5708'+'4533c0'+'498bce'+'e8')); uniq(nd,bytes.fromhex('89903c010000'+'488b00'+'488b4038'+'ff15')); uniq(nd,bytes.fromhex('488b03'+'488bcb'+'488b4060'+'ff15'))
assert struct.unpack_from('<Q',img,one('??_7Human_Server@@6B@')+0x38)[0]-pe.OPTIONAL_HEADER.ImageBase==one('?Init@Human_Server@@') and struct.unpack_from('<Q',img,one('??_7Human_Server@@6B@')+0x60)[0]-pe.OPTIONAL_HEADER.ImageBase==one('?PostInit@Human_Server@@')
for k,p in G.items(): o.append('constexpr uint32_t RVA_%s=%#x;'%(k,one(p)))
for c,m in F:
    v=[x[1] for x in fields(IDX[c][1]) if x[0]=='m' and x[2]==m]; assert len(v)==1,(c,m)
    o.append('constexpr uint32_t OFF_%s_%s=%#x;'%('CommandQueue' if c.startswith('StaticQueue') else c.replace('::','_'),m,v[0]))
# The server's pool of network commands: a free list of items, each a next-free pointer followed by the command.
for c,m,n in [('PoolAllocator<sNetworkCommand,512>','m_pFirstFree','CommandPool_m_pFirstFree'),('PoolAllocator<sNetworkCommand,512>::PoolItem','userItem','CommandPoolItem_userItem')]:
    v=[x[1] for x in fields(IDX[c][1]) if x[0]=='m' and x[2]==m]; assert len(v)==1,(c,m)
    o.append('constexpr uint32_t OFF_%s=%#x;'%(n,v[0]))
for c in SIZES: o.append('constexpr uint32_t SIZE_%s=%#x;'%(c.replace('::','_'),IDX[c][2]))
open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','src','offsets.h'),'w').write('\n'.join(o)+'\n')
print('\n'.join(o))
