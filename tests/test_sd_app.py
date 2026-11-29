"""GO1V tests. Synthetic native-API fixtures are separate from cold SD proofs."""
from pathlib import Path
import fnmatch
import struct
import subprocess
from tempfile import TemporaryDirectory
import unittest

from unicorn import Uc,UC_ARCH_ARM,UC_MODE_ARM,UC_MODE_BIG_ENDIAN,UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_PC,UC_ARM_REG_LR,UC_ARM_REG_SP,UC_ARM_REG_R0,UC_ARM_REG_CPSR,UC_CPU_ARM_926,UC_CPU_ARM_TI925T
from emulator.board import ROOT
from tools.go1asm import assemble
from tools.build_catch_game import compile_game
from tools.build_sd_app import build
from tools.build_native_app import compile_native
from tools.build_jvm import JDK
from tools.prove_sd_app import state,catalog_state
from tools.setup_arm_toolchain import EXECUTABLE
from tools.sd_image import Fat16,create_image
from tools.install_sd_app import install


JAVA_TOOLS=(JDK/'javac.exe').exists()


class AssemblerTests(unittest.TestCase):
    def test_labels_and_negative_immediates_and_ascii_pool(self):
        program=assemble('set r0 -4\nagain: text r0 r1 "HELLO"\nyield again')
        self.assertEqual(struct.unpack('>4sHHHHI',program[:16]),(b'GO1V',1,16,3,0,6))
        self.assertEqual(struct.unpack('>I',program[20:24])[0],0xfffffffc)
        self.assertEqual(struct.unpack('>I',program[36:40])[0],1)
        self.assertTrue(program.endswith(b'HELLO\0'))

    def test_invalid_programs_are_rejected(self):
        for source in ('', 'set r8 0', 'jmp nowhere', 'yield 2', 'rect r4', 'clear 65536',
                       'foo r0', 'text r0 r1 "'+('X'*65)+'"', 'a: halt\na: halt',
                       'set r0 0x100000000'):
            with self.subTest(source=source),self.assertRaises(ValueError):assemble(source)


class CardInstallTests(unittest.TestCase):
    def test_installing_two_named_apps_keeps_both_in_catalog(self):
        with TemporaryDirectory() as folder:
            card=Path(folder)/'card.img'
            install(ROOT/'apps/card_demo.go1asm',card)
            install(ROOT/'apps/card_second.go1asm',card)
            volume=Fat16(card.read_bytes())
            entries={e['name']:e for e in volume.entries()}
            self.assertEqual(set(entries),{'DEMO.GO1','SECOND.GO1'})
            for name,source in (('DEMO.GO1','card_demo.go1asm'),('SECOND.GO1','card_second.go1asm')):
                e=entries[name];offset=volume.data+(e['cluster']-2)*volume.cluster_bytes
                self.assertEqual(volume.image[offset:offset+e['size']],assemble((ROOT/'apps'/source).read_text()))

    def test_replacing_application_keeps_other_files_and_reclaims_old_chain(self):
        volume=Fat16(create_image())
        volume.add_file('APP.GO1',b'a'*2200)
        volume.add_file('KEEP.DAT',b'keep me')
        keep=next(e for e in volume.entries() if e['name']=='KEEP.DAT')
        keep_offset=volume.data+(keep['cluster']-2)*volume.cluster_bytes
        unchanged=bytes(volume.image[keep_offset:keep_offset+volume.cluster_bytes])
        def allocated():
            return sum(volume.image[volume.fat+c*2:volume.fat+c*2+2]!=b'\0\0' for c in range(2,volume.clusters+2))
        self.assertEqual(allocated(),4)
        for _ in range(3):
            volume.replace_file('APP.GO1',b'b'*12)
            self.assertEqual(allocated(),2)
            volume.replace_file('APP.GO1',b'c'*2200)
            self.assertEqual(allocated(),4)
        self.assertEqual(bytes(volume.image[keep_offset:keep_offset+volume.cluster_bytes]),unchanged)
        self.assertEqual(len(volume.entries()),2)
        original=bytes(volume.image)
        with self.assertRaises(ValueError):volume.replace_file('APP.GO1',b'x'*len(volume.image))
        self.assertEqual(volume.image,original)

    def test_corrupt_old_chain_is_not_overwritten(self):
        volume=Fat16(create_image());volume.add_file('APP.GO1',b'a')
        cluster=volume.entries()[0]['cluster']
        volume.image[volume.fat+cluster*2:volume.fat+cluster*2+2]=cluster.to_bytes(2,'little')
        original=bytes(volume.image)
        with self.assertRaises(ValueError):volume.replace_file('APP.GO1',b'new')
        self.assertEqual(volume.image,original)

    def test_installer_ensure_keeps_user_application_then_explicit_install_changes_it(self):
        with TemporaryDirectory() as folder:
            card=Path(folder)/'card.img';source=Path(folder)/'custom.go1asm'
            source.write_text('halt',encoding='utf-8')
            self.assertEqual(install(source,card),'created')
            original=card.read_bytes()
            source.write_text('clear 65535\nhalt',encoding='utf-8')
            self.assertEqual(install(source,card,ensure=True),'kept')
            self.assertEqual(card.read_bytes(),original)
            self.assertEqual(install(source,card),'installed')
            volume=Fat16(card.read_bytes());entry=volume.entries()[0]
            offset=volume.data+(entry['cluster']-2)*volume.cluster_bytes
            self.assertEqual(volume.image[offset:offset+entry['size']],assemble(source.read_text()))


@unittest.skipUnless(EXECUTABLE.exists(),'Pinned ARM compiler is not installed')
class NativeVmTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        original=next((ROOT/'analysis/extracted').glob('SC*.bin')).read_bytes()
        with TemporaryDirectory() as folder:
            payload,cls.entry,_=compile_game(Path(folder),'patches/sd_app.c')
        cls.image,cls.manifest=build(original,payload,cls.entry)

    def fixture(self,program,missing=False,short_read=False,files=None,pool_free=0x180000,budget=500000):
        # This deliberately substitutes SFS/graphics/allocator for fast CPU unit
        # tests. tools.prove_sd_app uses actual firmware APIs and SD/SPI instead.
        uc=Uc(UC_ARCH_ARM,UC_MODE_ARM|UC_MODE_BIG_ENDIAN)
        uc.ctl_set_cpu_model(UC_CPU_ARM_TI925T)
        uc.mem_map(0,0x800000);uc.mem_write(0,self.image)
        uc.mem_map(0x04000000,0x400000);uc.mem_map(0x40000000,0x10000)
        uc.mem_map(0x81003000,0x1000)  # system counter (api->ms)
        uc.mem_map(0x89000000,0x1000)  # RTC (api->clock): all zero, 1980-01-01
        # Dynamic App Heap as a ThreadX byte pool with one free 1.5 MiB block;
        # only its headers are read, allocations come from the stub below.
        pool_start,pool_size=0x04300000,pool_free
        uc.mem_write(0x042c4d50,struct.pack('>8I',0x42595445,0,0,0,0,0,pool_start,pool_size))
        uc.mem_write(pool_start,struct.pack('>II',pool_start+pool_size,0xffffeeee))
        calls=dict(opens=[],closed=0,find_closed=[],freed=[],rects=[],texts=[],allocation_sizes=[],allocated=[],creates=[],heaps=[],timers=[],stopped=[],repaints=[],flushes=[])
        if files is None:
            files={'E:\\APPS.LST':b'DEMO.GO1\r\nSECOND.GO1\r\n','E:\\DEMO.GO1':program,
                   'E:\\SECOND.GO1':assemble((ROOT/'apps/card_second.go1asm').read_text())}
        if missing:files.pop('E:\\DEMO.GO1',None)
        # Stub allocations start low in RAM, clear of the pool, clock and loader state.
        handles={};positions={};searches={};heap_next=0x04000000
        def wide(address):
            raw=bytes(uc.mem_read(address,512))
            end=next(i for i in range(0,len(raw),2) if raw[i:i+2]==b'\0\0')
            return raw[:end].decode('utf-16-be')
        def found(data,name):
            # Firmware find data: attributes u16 at 0x14, size at 0x18, UCS-2 long name at 0x1c.
            uc.mem_write(data+0x14,(0x20).to_bytes(2,'big'));uc.mem_write(data+0x18,len(files[name]).to_bytes(4,'big'))
            uc.mem_write(data+0x1c,(name.rsplit('\\',1)[1]+'\0').encode('utf-16-be'))
        def stub(uc,pc,size,_):
            nonlocal heap_next
            args=[uc.reg_read(UC_ARM_REG_R0+i) for i in range(4)]
            r0,r1,r2,r3=args;result=0
            self.assertEqual(uc.reg_read(UC_ARM_REG_SP)&7,0)
            if pc==0x5edc5e:  # SFS_CreateFile: modes 0x31 read, 0x22 create, 0x33 update, 0x52 append
                name=wide(r0)
                calls['opens'].append((name,r1))
                if r1==0x22 or (r1==0x52 and name not in files):
                    files[name]=b''
                if name in files:
                    result=len(handles)+1;handles[result]=name
                    positions[result]=len(files[name]) if r1==0x52 else 0
            elif pc==0x5ee4d0:  # SFS_WriteFile(handle, data, size, &written, 0)
                name=handles[r0];at=positions[r0];data=bytes(uc.mem_read(r1,r2));old=files[name]
                files[name]=old[:at]+data+old[at+len(data):];positions[r0]=at+len(data)
                uc.mem_write(r3,len(data).to_bytes(4,'big'));calls.setdefault('writes',[]).append((name,data))
            elif pc==0x5edf3c:result=0 if files.pop(wide(r0),None) is not None else 5  # SFS_DeleteFile
            elif pc==0x5ede70:  # SFS_CreateDirectory: an error when it exists
                folders=calls.setdefault('folders',set());name=wide(r0).lower()
                result=0x10 if name in folders else 0;folders.add(name)
            elif pc==0x5ee04a:  # SFS_RenameFile(from, to, 0)
                old,new=wide(r0),wide(r1)
                result=5 if old not in files or new in files else 0
                if not result:files[new]=files.pop(old)
            elif pc==0x5ee59e:uc.mem_write(r1,len(files[handles[r0]]).to_bytes(4,'big'))
            elif pc==0x6a5438:
                calls['allocation_sizes'].append(r0);calls['heaps'].append(r1);result=heap_next
                calls['allocated'].append(result);heap_next+=(r0+7)&~7
            elif pc==0x5ee49e:
                data=files[handles[r0]];at=positions[r0]
                chunk=data[at:at+r2]
                if short_read and handles[r0]=='E:\\DEMO.GO1':chunk=chunk[:-1]
                positions[r0]=at+len(chunk)
                uc.mem_write(r1,chunk);uc.mem_write(r3,len(chunk).to_bytes(4,'big'))
            elif pc==0x5ee526:  # SFS_SetFilePointer(handle, high, low, origin 0)
                self.assertEqual((r1,r3),(0,0))
                positions[r0]=r2
            elif pc==0x5ee484:calls['closed']+=1
            elif pc==0x5ee5c0:  # SFS_FindFirstFile(pattern, data): handle or 0
                folder,_,mask=wide(r0).rpartition('\\')
                matches=[n for n in files if n.rpartition('\\')[0].lower()==folder.lower()
                         and fnmatch.fnmatch(n.rpartition('\\')[2].lower(),mask.lower())]
                if matches:
                    result=0x100+len(searches);searches[result]=matches[1:];found(r1,matches[0])
            elif pc==0x5ee8ba:  # SFS_FindNextFile(handle, data): 0 on a match
                if searches[r0]:found(r1,searches[r0].pop(0))
                else:result=7
            elif pc==0x5ee94a:calls['find_closed'].append(r0)
            elif pc==0x6a5468:calls['freed'].append(r0)
            elif pc==0x60f74e:calls.setdefault('sokoban',[]).append(r1)  # the original game window handler
            elif pc==0x4c65ac:calls['rects'].append((r1,r2,r3))
            elif pc==0x4cf432:
                count=int.from_bytes(uc.mem_read(uc.reg_read(UC_ARM_REG_SP),4),'big')
                calls['texts'].append(bytes(uc.mem_read(r3,count*2)).decode('utf-16-be'))
            elif pc==0x4d7da2:calls['creates'].append((r0,r1));result=1
            elif pc==0x1f55ee:calls['timers'].append((r0,r1,r2));result=7
            elif pc==0x1f5640:calls['stopped'].append(r0);result=1
            elif pc==0x4d67d2:calls['repaints'].append(r0);result=1
            elif pc==0x1d081e:calls['flushes'].append((r1,r2))
            uc.reg_write(UC_ARM_REG_R0,result)
            uc.reg_write(UC_ARM_REG_PC,uc.reg_read(UC_ARM_REG_LR))
        for pc in (0x60f74e,0x4a14c6,0x4cc4a0,0x4c5b68,0x5edc5e,0x5ee59e,0x6a5438,0x5ee49e,0x5ee484,0x6a5468,0x4c65ac,0x4cf432,0x4d7da2,
                   0x1f55ee,0x1f5640,0x4d67d2,0x1d081e,0x5ee526,0x5ee5c0,0x5ee8ba,0x5ee94a,
                   0x5ee4d0,0x5edf3c,0x5ede70,0x5ee04a):
            uc.hook_add(UC_HOOK_CODE,stub,begin=pc,end=pc)
        class Guest:pass
        guest=Guest();guest.uc=uc
        self.last_uc=uc
        def event(msg,entrypoint=None,param=0):
            uc.reg_write(UC_ARM_REG_CPSR,0x2f3)
            uc.reg_write(UC_ARM_REG_SP,0x4000e000)
            uc.reg_write(UC_ARM_REG_LR,0x4000f001)
            uc.reg_write(UC_ARM_REG_R0,0x160002)
            uc.reg_write(UC_ARM_REG_R0+1,msg)
            uc.reg_write(UC_ARM_REG_R0+2,param)
            if msg==0xf020:
                uc.mem_write(param,bytes([7]))  # stub timer id
                clock=int.from_bytes(uc.mem_read(0x81003004,4),'big')+20  # system counter, 20 ms per tick
                uc.mem_write(0x81003004,clock.to_bytes(4,'big'))
            uc.emu_start(entrypoint or self.entry,0x4000f000,count=budget)
            self.assertEqual(uc.reg_read(UC_ARM_REG_PC),0x4000f000)
            self.assertEqual(uc.reg_read(UC_ARM_REG_SP),0x4000e000)
            result=state(guest);result['catalog_state']=catalog_state(guest)
            return result
        return event,calls

    def test_every_allocation_uses_the_app_heap(self):
        # Any other heap type makes a large request assert and reboot the phone.
        event,calls=self.fixture(assemble((ROOT/'apps/card_demo.go1asm').read_text()))
        event(0xf021);event(0xfa1b);event(0xfa17)
        self.assertTrue(calls['heaps'])
        self.assertEqual(set(calls['heaps']),{0x44444444})

    def test_native_program_runs_from_the_heap_and_returns_to_list(self):
        program=compile_native(ROOT/'apps/card_native.c')
        event,calls=self.fixture(program)
        event(0xf021)
        loaded=event(0xfa1b)
        self.assertEqual((loaded['mode'],loaded['status']),(2,0))
        self.assertIn(1<<20,calls['allocation_sizes'])
        self.assertEqual(set(calls['heaps']),{0x44444444})
        for line in ('NATIVE GO1N','HEAP 1024 KB','APPS.LST 22','KEYS 0'):
            self.assertIn(line,calls['texts'])
        event(0xfa04);event(0xfa04);event(0xfa02)
        self.assertIn('KEYS 3',calls['texts'])
        self.assertEqual(calls['rects'][-1],(((84)<<16)|94,((107)<<16)|117,0x07ff))
        done=event(0xfa1b)
        self.assertEqual((done['mode'],done['code'],done['status']),(0,0,0))
        event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_allocation_that_does_not_fit_is_refused_before_the_firmware(self):
        program=compile_native(ROOT/'apps/card_native.c')
        event,calls=self.fixture(program,pool_free=0x80000)
        event(0xf021);loaded=event(0xfa1b)
        self.assertEqual(loaded['mode'],2)
        self.assertNotIn(1<<20,calls['allocation_sizes'])
        self.assertIn('HEAP FAILED',calls['texts'])
        event,calls=self.fixture(program,pool_free=0x400)
        event(0xf021);self.assertEqual(event(0xfa1b)['status'],3)

    def test_native_timer_screen_flush_and_repaint(self):
        program=compile_native(ROOT/'apps/card_screen.c')
        event,calls=self.fixture(program)
        event(0xf021);event(0xfa1b)
        self.assertEqual(calls['flushes'][-1],(0,(175<<16)|219))
        self.assertEqual(calls['timers'],[(0x160002,500,1)])
        uc_ticks=event(0xf020,param=0x40000100)  # parameter points to the timer id byte
        self.assertEqual(uc_ticks['mode'],2)
        event(0xfa1b)
        self.assertEqual(calls['stopped'],[7])
        self.assertEqual(calls['repaints'],[2])

    def test_snake_full_screen_movement_pause_wall_restart_and_exit(self):
        event,calls=self.fixture(compile_native(ROOT/'apps/card_snake.c'))
        event(0xf021);event(0xfa1b)
        def pixel(x,y):
            return int.from_bytes(self.last_uc.mem_read(0x04280200+(y*176+x)*2,2),'big')
        def tick():
            event(0xf020,param=0x40000100)
        self.assertEqual(calls['flushes'][-1],(0,(175<<16)|219))
        self.assertEqual(pixel(175,217),0x9dc7)
        self.assertEqual(pixel(80,106),0)
        event(0xfa03)  # opposite direction is ignored
        tick()
        self.assertEqual(pixel(88,106),0)
        self.assertEqual(pixel(56,106),0x9dc7)
        event(0xfa1b)  # pause: timer events do not move the snake
        before=bytes(self.last_uc.mem_read(0x04280200,176*220*2))
        tick()
        self.assertEqual(bytes(self.last_uc.mem_read(0x04280200,176*220*2)),before)
        self.assertIn('PAUSE',calls['texts'])
        event(0xfa1b)
        for _ in range(12): tick()
        self.assertIn('GAME OVER',calls['texts'])
        event(0xfa1b)
        self.assertEqual(pixel(80,106),0)
        self.assertEqual(pixel(88,106),0x9dc7)
        self.assertEqual(event(0xfa17)['mode'],0)

    def test_editor_arm_input_save_and_close(self):
        from tools.build_editor import build as build_editor
        program=build_editor()
        icon=struct.unpack_from('>I',program,24)[0]
        self.assertGreater(icon,0)
        self.assertEqual(struct.unpack_from('>HH',program,icon),(16,16))
        event,calls=self.fixture(program,budget=8000000)
        event(0xf021); loaded=event(0xfa1b)
        self.assertEqual((loaded['mode'],loaded['status']),(2,0))
        self.assertEqual(calls['flushes'][-1],(0,(175<<16)|219))
        event(0xfa09)  # Russian АБВГ: first press inserts lower-case а
        event(0xfa03)  # commit and move to the start
        event(0xfa1b)  # insert newline before the letter
        event(0xfa16)  # menu
        event(0xfa1b)  # save -> name dialog
        event(0xfa1b)  # NOTE.TXT -> verified temporary write and rename
        self.assertTrue(any(data=='\nа'.encode('utf-8') for _,data in calls.get('writes',[])))
        event(0xfa16);event(0xfa01);event(0xfa1b)  # menu -> last item: reader
        event(0xfa10);event(0xfa04);event(0xfa17)  # no input, page forward, back to edit
        event(0xfa18)  # clean document: red key exits
        self.assertEqual(event(0xf024)['mode'],0)
        event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_editor_streams_large_markdown_on_arm(self):
        from tools.build_editor import build as build_editor
        files={'E:\\DEMO.GO1':build_editor(),
               'E:\\BIG.MD':b'```\r\n'+b'*code*\r\n'*20000+b'```\r\n# End\r\n'}
        event,calls=self.fixture(files['E:\\DEMO.GO1'],files=files,budget=30000000)
        event(0xf021);event(0xfa1b)
        event(0xfa16);event(0xfa02);event(0xfa02);event(0xfa1b)  # Open
        self.assertEqual(event(0xfa1b)['mode'],2)  # BIG.MD, larger than RAW_CAP
        self.assertTrue(any(name=='E:\\BIG.MD' for name,_ in calls['opens']))
        event(0xfa0a)  # 3: seek to end, incrementally
        for _ in range(14):
            self.assertEqual(event(0xf020,param=0x40000100)['mode'],2)
        event(0xfa08)  # 1: start
        event(0xfa04);event(0xfa03)  # page forward / back
        event(0xfa17)  # close the read-only file
        self.assertFalse(calls.get('writes',[]))
        self.assertEqual(event(0xfa18)['mode'],0)
        event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_native_program_gets_soft_keys_and_long_right_soft_returns(self):
        event,calls=self.fixture(compile_native(ROOT/'apps/card_native.c'))
        event(0xf021);event(0xfa1b)
        for message in (0xfa16,0xfa17,0xfb17,0xfe01,0xfd01):
            result=event(message)
            self.assertEqual((result['mode'],result['event']),(2,message))
        back=event(0xfc17)
        self.assertEqual((back['mode'],back['code']),(0,0))
        self.assertEqual(calls['repaints'],[2])

    @unittest.skipUnless(JAVA_TOOLS,'Local JDK required')
    def test_java_vm_runs_a_program_from_jars(self):
        from tools.build_java_phone import build_app,build_vm,zip_directory
        from tools.build_jvm import LIBRARY,build_library
        build_library()
        with TemporaryDirectory() as folder:
            library=Path(folder)/'JAVALIB.JAR'
            zip_directory(LIBRARY,library)
            files={'E:\\JAVA.GO1':build_vm(),
                   'E:\\JAVALIB.JAR':library.read_bytes(),
                   'E:\\APP.JAR':build_app([ROOT/'apps/java/Hello.java'],'Hello')}
        event,calls=self.fixture(b'',files=files,budget=400000000)
        event(0xf021);loaded=event(0xfa1b)
        self.assertEqual((loaded['mode'],loaded['status']),(2,0))
        self.assertEqual(calls['timers'][0],(0x160002,1,0))  # one-shot; each tick arms the next
        for _ in range(200):
            event(0xf020,param=0x40000100)
            if '[finished]' in calls['texts']:break
        for line in ('B220 + GO1 JVM','fib(15) = 610','[n0, n1, n4, n9, n16]','thread sum 6','slept true','[finished]'):
            self.assertIn(line,calls['texts'])
        event(0xfa1b);event(0xf022)  # OK after the end exits; closing frees everything
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))
        # Failed opens: the missing file and the Bluetooth settings (patches/bt_net.c).
        self.assertEqual(calls['closed'],len([o for o in calls['opens'] if o[0] not in ('E:\\MISSING','E:\\APPS\\BTNET.CFG')]))

    @unittest.skipUnless(JAVA_TOOLS,'Local JDK required')
    def test_java_vm_lists_jars_and_returns_to_the_list(self):
        from tools.build_java_phone import build_app,build_vm,zip_directory
        from tools.build_jvm import LIBRARY,build_library
        build_library()
        hello=build_app([ROOT/'apps/java/Hello.java'],'Hello')
        with TemporaryDirectory() as folder:
            library=Path(folder)/'JAVALIB.JAR'
            zip_directory(LIBRARY,library)
            files={'E:\\JAVA.GO1':build_vm(),'E:\\JAVALIB.JAR':library.read_bytes(),
                   'E:\\JAVA\\Zeta Hello.jar':hello,'E:\\JAVA\\NOTES.TXT':b'not a game',
                   'E:\\JAVA\\Игра.JAR':hello,'E:\\APP.JAR':b'not used while JAVA has games'}
        event,calls=self.fixture(b'',files=files,budget=400000000)
        event(0xf021);event(0xfa1b)
        # Sorted by name, ".jar" hidden, no other files; the search is closed.
        self.assertEqual(calls['texts'][-3:],['Java','Zeta Hello','Игра'])
        self.assertEqual(calls['find_closed'],[0x100,0x101])  # the list's search of the root, then the JARs
        self.assertEqual(calls['timers'],[])
        event(0xfa02);event(0xfb02)  # down: second game selected
        self.assertEqual(calls['texts'][-3:],['Java','Zeta Hello','Игра'])
        event(0xfa1b)
        self.assertIn(('E:\\JAVA\\Игра.JAR',0x31),calls['opens'])
        self.assertNotIn('E:\\APP.JAR',[name for name,_ in calls['opens']])
        for _ in range(200):
            event(0xf020,param=0x40000100)
            if '[finished]' in calls['texts']:break
        self.assertIn('fib(15) = 610',calls['texts'])
        block=max(calls['allocation_sizes'])
        event(0xfa1b)  # OK after the end: VM memory freed, list again
        self.assertEqual(calls['texts'][-3:],['Java','Zeta Hello','Игра'])
        self.assertIn(calls['allocated'][calls['allocation_sizes'].index(block)],calls['freed'])
        # The VM ran on one-shot timers only; none is left running after the end.
        self.assertTrue(calls['timers'] and all(not periodic for _,_,periodic in calls['timers']))
        event(0xfa17)  # right soft key on the list: back to SD Apps
        event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))
        self.assertEqual(calls['closed'],len([o for o in calls['opens'] if o[0] in files]))

    def test_java_list_shows_midlet_names_and_icons(self):
        import io,zipfile
        from PIL import Image
        from tools.build_java_phone import build_vm
        def png(size,mode,color):
            image=Image.new('RGBA',size,(0,0,0,0))
            for x in range(1,size[0]-1):
                for y in range(1,size[1]-1):image.putpixel((x,y),color)
            if mode=='P':image=image.convert('P')
            out=io.BytesIO();image.save(out,'PNG');return out.getvalue()
        def jar(manifest,entries,method):
            out=io.BytesIO()
            with zipfile.ZipFile(out,'w',method) as archive:
                archive.writestr('META-INF/MANIFEST.MF',manifest)
                for name,data in entries.items():archive.writestr(name,data)
            return out.getvalue()
        red=png((28,28),'P',(255,0,0,255))   # MIDlet-Icon, stored, scaled down to 16x16
        green=png((20,20),'RGBA',(0,255,0,255))   # icon field of MIDlet-1, deflated
        files={'E:\\JAVA.GO1':build_vm(),
               'E:\\JAVA\\a_long_file_name.jar':jar('Manifest-Version: 1.0\r\nMIDlet-Name: Игра\r\n'
                                                    ' Тест\r\nMIDlet-Icon: /icon.png\r\nMIDlet-1: X, , Main\r\n',
                                                    {'icon.png':red},zipfile.ZIP_STORED),
               'E:\\JAVA\\b.jar':jar('MIDlet-1: Opera, /i.png, Main\r\nMIDlet-Name: Opera Mini\r\n',
                                     {'i.png':green},zipfile.ZIP_DEFLATED),
               'E:\\JAVA\\c.jar':jar('Main-Class: Hello\r\n',{},zipfile.ZIP_DEFLATED)}
        event,calls=self.fixture(b'',files=files,budget=400000000)
        event(0xf021);event(0xfa1b)
        self.assertEqual(calls['texts'][-4:],['Java','ИграТест','Opera Mini','c'])
        screen=lambda x,y:int.from_bytes(self.last_uc.mem_read(0x04280200+(y*176+x)*2,2),'big')
        # Rows at y=28 and 50, icons at x=6, y+1: red scaled to the full 16x16, green 20x20 too.
        self.assertEqual(screen(6+8,29+8),0xf800)
        self.assertEqual(screen(6+8,51+8),0x07e0)
        self.assertEqual(screen(6+8,73+8),0)      # no icon in the third row
        event(0xfa17);event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_java_vm_says_where_to_put_jars(self):
        from tools.build_java_phone import build_vm
        files={'E:\\JAVA.GO1':build_vm()}
        event,calls=self.fixture(b'',files=files,budget=400000000)
        event(0xf021);event(0xfa1b)
        self.assertEqual(calls['texts'][-4:],['Java','No games','Put .jar files into','E:\\JAVA\\'])
        self.assertEqual(calls['find_closed'],[0x100])  # only the list's search of the root

    @unittest.skipUnless(JAVA_TOOLS,'Local JDK required')
    def test_java_vm_runs_a_midlet_with_keys(self):
        from tools.build_java_phone import build_app,build_vm,zip_directory
        from tools.build_jvm import LIBRARY,build_library
        build_library()
        with TemporaryDirectory() as folder:
            library=Path(folder)/'JAVALIB.JAR'
            zip_directory(LIBRARY,library)
            files={'E:\\JAVA.GO1':build_vm(),
                   'E:\\JAVALIB.JAR':library.read_bytes(),
                   'E:\\APP.JAR':build_app([ROOT/'apps/java/Bounce.java'],'Bounce',True)}
        event,calls=self.fixture(b'',files=files,budget=2000000000)
        event(0xf021);event(0xfa1b)
        self.assertIn('Loading MIDlet...',calls['texts'])
        for _ in range(120):
            event(0xf020,param=0x40000100)
            if len(calls['flushes'])>=3:break
        self.assertGreaterEqual(len(calls['flushes']),3)
        # Frame buffer: navy background and white title glyphs (GameCanvas, flushGraphics).
        frame=struct.unpack('>%dH'%(176*220),bytes(self.last_uc.mem_read(0x04280200,176*220*2)))
        self.assertEqual(frame[100*176+5],0x10c7)
        self.assertGreater(sum(1 for p in frame[:176*16] if p==0xffff),30)
        before=len(calls['flushes'])
        event(0xfa04);event(0xfb04)  # right press and release go to the MIDlet
        for _ in range(10):event(0xf020,param=0x40000100)
        self.assertGreater(len(calls['flushes']),before)
        event(0xfc17)  # long right soft key: back to the list, GO1_CLOSE frees the VM
        event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    @unittest.skipUnless(JAVA_TOOLS,'Local JDK required')
    def test_jit_output_matches_the_interpreter(self):
        """Hot loops compiled to ARM (jvm/jit.c) print what the host interpreter prints,
        exceptions thrown from compiled code included."""
        from tools.build_java_phone import build_app,build_vm,zip_directory
        from tools.build_jvm import LIBRARY,build_library,build_host
        build_library();host=build_host();vm=build_vm()
        # BlitTest: the blits on the big-endian phone (half-word joins depend on byte order).
        for name in ('JitTest','JitTest2','JitTest3','JitTest4','BlitTest','CopyTest'):
            with TemporaryDirectory() as folder:
                library=Path(folder)/'JAVALIB.JAR'
                zip_directory(LIBRARY,library)
                app=build_app([ROOT/f'jvm/iotests/{name}.java'],name)
                jar=Path(folder)/'APP.JAR';jar.write_bytes(app)
                expected=subprocess.run([str(host),'-cp',str(LIBRARY),'-jar',str(jar)],capture_output=True,text=True,timeout=300).stdout
                files={'E:\\JAVA.GO1':vm,'E:\\JAVALIB.JAR':library.read_bytes(),'E:\\APP.JAR':app}
            event,calls=self.fixture(b'',files=files,budget=2000000000)
            event(0xf021);event(0xfa1b)
            for _ in range(600):
                event(0xf020,param=0x40000100)
                if '[finished]' in calls['texts']:break
            self.assertIn('[finished]',calls['texts'],name)
            # The console wraps lines at 28 characters.
            for line in expected.splitlines():
                for at in range(0,len(line),28):self.assertIn(line[at:at+28],calls['texts'],(name,line))

    @unittest.skipUnless(JAVA_TOOLS,'Local JDK required')
    def test_midlet_does_not_get_the_release_of_the_launching_key(self):
        from tools.build_java_phone import build_app,build_vm,zip_directory
        from tools.build_jvm import LIBRARY,build_library
        build_library()
        with TemporaryDirectory() as folder:
            library=Path(folder)/'JAVALIB.JAR'
            zip_directory(LIBRARY,library)
            files={'E:\\JAVA.GO1':build_vm(),
                   'E:\\JAVALIB.JAR':library.read_bytes(),
                   'E:\\APP.JAR':build_app([ROOT/'jvm/iotests/KeyRelease.java'],'KeyRelease',True)}
        event,calls=self.fixture(b'',files=files,budget=2000000000)
        event(0xf021);event(0xfa1b)  # OK pressed in the loader: the MIDlet starts
        for _ in range(120):
            event(0xf020,param=0x40000100)
            if calls['flushes']:break
        self.assertTrue(calls['flushes'])
        event(0xfb1b)  # its release: not the MIDlet's
        for _ in range(20):event(0xf020,param=0x40000100)
        console=lambda:''.join(dict.fromkeys(calls['texts']))  # wrapped lines, in order
        self.assertNotIn('keyReleased',console())  # an uncaught Error would show its stack
        event(0xfa04);event(0xfb04)  # right, pressed and released in the MIDlet
        for _ in range(40):
            event(0xf020,param=0x40000100)
            if 'keyReleased' in console():break
        self.assertIn('KeyRelease$1.keyReleased',console())

    def red_key_run(self,main):
        from tools.build_java_phone import build_app,build_vm,zip_directory
        from tools.build_jvm import LIBRARY,build_library
        build_library()
        with TemporaryDirectory() as folder:
            library=Path(folder)/'JAVALIB.JAR'
            zip_directory(LIBRARY,library)
            files={'E:\\JAVA.GO1':build_vm(),
                   'E:\\JAVALIB.JAR':library.read_bytes(),
                   'E:\\APP.JAR':build_app([ROOT/'jvm/iotests/RedKey.java',ROOT/'jvm/iotests/RedKeyStuck.java'],main,True)}
        event,calls=self.fixture(b'',files=files,budget=2000000000)
        event(0xf021);event(0xfa1b)
        for _ in range(120):
            event(0xf020,param=0x40000100)
            if calls['flushes']:break
        self.assertTrue(calls['flushes'])
        event(0xfa18);event(0xfb18)  # red key
        return event,calls

    def test_red_key_calls_destroy_app_and_ends_the_midlet(self):
        event,calls=self.red_key_run('RedKey')
        for _ in range(20):
            state=event(0xf020,param=0x40000100)
            if state['mode']==0:break
        # destroyApp(true) ran, then the VM ended although a MIDlet thread still lives.
        self.assertIn((r'E:\DESTROY.TXT',b'bye'),calls.get('writes',[]))
        self.assertEqual(state['mode'],0)
        event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_red_key_closes_a_midlet_whose_destroy_app_hangs(self):
        event,calls=self.red_key_run('RedKeyStuck')
        modes=[event(0xf020,param=0x40000100)['mode'] for _ in range(200)]  # 20 ms per tick
        self.assertIn((r'E:\DESTROY.TXT',b'bye'),calls.get('writes',[]))
        self.assertEqual(modes[:100].count(0),0)  # 2 s: still waiting for destroyApp
        self.assertEqual(modes[-1],0)              # closed after the 3 s grace time
        event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_icon_is_listed_and_program_with_icon_runs(self):
        from tools.build_native_app import icon_bytes
        icon=ROOT/'jvm/phone_main.png'
        program=compile_native(ROOT/'apps/card_native.c',icon=icon)
        event,calls=self.fixture(program)
        self.assertEqual(event(0xf021)['catalog_state']['names'],['DEMO.GO1','SECOND.GO1'])
        block=icon_bytes(icon)
        rgb,alpha=block[4:516],block[516:]
        i=next(n for n in range(256) if alpha[n]==255)   # an opaque pixel of the first row (y=32)
        x,y=6+i%16,32+2+i//16
        screen=bytes(self.last_uc.mem_read(0x04280200+(y*176+x)*2,2))
        self.assertEqual(screen,rgb[i*2:i*2+2])
        self.assertIn(((6<<16)|34,(21<<16)|49),calls['flushes'])
        # The second program (GO1V bytecode) has no icon: nothing drawn in its row.
        self.assertEqual(bytes(self.last_uc.mem_read(0x04280200+((58+8)*176+6+8)*2,2)),b'\0\0')
        self.assertEqual(event(0xfa1b)['status'],0)
        self.assertIn('DEMO.GO1',calls['texts'])   # no title: the file name
        broken=bytearray(program);struct.pack_into('>I',broken,24,len(program)-10)   # icon not at the end
        event,calls=self.fixture(bytes(broken))
        event(0xf021)
        self.assertEqual(event(0xfa1b)['status'],5)

    def test_program_writes_appends_renames_and_deletes_files(self):
        program=compile_native(ROOT/'apps/card_files.c')
        event,calls=self.fixture(program)
        event(0xf021);result=event(0xfa1b)
        self.assertEqual(result['status'],0)
        self.assertIn('FILES OK',calls['texts'])
        self.assertEqual([m for n,m in calls['opens'] if n.endswith('A.TXT')][:3],[0x22,0x52,0x33])
        self.assertEqual(calls['writes'],[(r'E:\GO1TEST\A.TXT',b'hello'),(r'E:\GO1TEST\A.TXT',b' world'),
                                          (r'E:\GO1TEST\A.TXT',b'J')])
        self.assertEqual(calls['folders'],{r'e:\go1test'})
        self.assertFalse([n for n in calls['opens'] if 'GO1TEST' in n[0] and n[0] not in (r'E:\GO1TEST\A.TXT',r'E:\GO1TEST\B.TXT')])
        event(0xfa1b);event(0xf022)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_bluetooth_spp_probe_calls_the_client_wrapper_and_logs_first(self):
        # The firmware SPP wrapper is replaced; on the phone it talks to the BT task.
        program=compile_native(ROOT/'apps/card_btspp.c')
        files={'E:\\APPS.LST':b'DEMO.GO1\r\n','E:\\DEMO.GO1':program,'E:\\BTSPP.TXT':b'AA:BB:CC:DD:EE:FF\r\n'}
        event,calls=self.fixture(program,files=files)
        uc=self.last_uc;spp=[];linked=0x04383574;callback=[]
        def firmware(uc,pc,size,_):
            r0,r1=uc.reg_read(UC_ARM_REG_R0),uc.reg_read(UC_ARM_REG_R0+1)
            log=files.get('E:\\BTSPP.LOG',b'')
            result=0
            if pc==0x2474da:spp.append(('activate',r0,log.rstrip().endswith(b'activate role %d...'%r0)))
            elif pc==0x2474f2:
                spp.append(('connect',bytes(uc.mem_read(r0,6)),r1));uc.mem_write(linked,b'\1')
            elif pc==0x247578:spp.append(('write',bytes(uc.mem_read(r0,r1))));result=r1
            elif pc==0x2475be:  # Read_FIFO: copies r1 bytes and moves the read index
                data=b'ECHO PING 1\r\n'[:r1]
                uc.mem_write(r0,data);spp.append(('read',r1));result=r1
                uc.mem_write(linked+0x14,struct.pack('>I',r1))
            elif pc==0x5f3d90:spp.append(('disconnect',));uc.mem_write(linked,b'\0')
            elif pc==0x247530:spp.append(('callback',));callback.append(r0)
            elif pc==0x247556:spp.append(('release',))
            elif pc==0x5f3b98:spp.append(('direct',r0,bytes(uc.mem_read(r1,8)),uc.reg_read(UC_ARM_REG_R0+2)))
            uc.reg_write(UC_ARM_REG_R0,result)
            uc.reg_write(UC_ARM_REG_PC,uc.reg_read(UC_ARM_REG_LR))
        for pc in (0x2474da,0x2474e6,0x2474f2,0x247578,0x2475be,0x5f3d90,0x5f5386,0x5f3b98,0x247530,0x247556):
            uc.hook_add(UC_HOOK_CODE,firmware,begin=pc,end=pc)
        uc.mem_write(linked,bytes(0x60))
        event(0xf021);event(0xfa1b)  # the list, then OK starts the program
        self.assertIn('AA:BB:CC:DD:EE:FF',calls['texts'])
        event(0xfa09)  # 2: activate role 2
        event(0xfa0a)  # 3: connect
        # The BT task calls the registered callback with an event (connect confirmation).
        uc.mem_write(0x04002000,struct.pack('>IIII',0x100c0004,0,0,0))
        uc.reg_write(UC_ARM_REG_R0,0x04002000);uc.reg_write(UC_ARM_REG_SP,0x4000d000)
        uc.reg_write(UC_ARM_REG_LR,0x4000f001);uc.reg_write(UC_ARM_REG_CPSR,0x2f3)  # as event(): big-endian data
        uc.emu_start(callback[0],0x4000f000,count=1000)
        event(0xfa0c)  # 5: send
        event(0xf020,param=0x04001000)  # timer: nothing in the FIFO, nothing is read
        uc.mem_write(linked+0x10,struct.pack('>I',13))  # the BT task wrote 13 bytes
        event(0xf020,param=0x04001000)  # timer: reads exactly those
        event(0xf020,param=0x04001000)  # timer: FIFO empty again
        event(0xfa0e)  # 7: disconnect
        event(0xfa0b)  # 4: SPP_Connect without the wrapper
        self.assertEqual(spp[0],('activate',2,True))
        self.assertEqual(spp[1],('callback',))
        self.assertEqual(callback[0]&1,1)  # Thumb code inside the loaded program
        self.assertEqual(spp[2],('connect',bytes.fromhex('FFEEDDCCBBAA'),0))
        self.assertEqual(spp[3],('write',b'PING 1\r\n'))
        self.assertEqual(spp[4],('read',13))
        self.assertEqual(sum(s[0]=='read' for s in spp),1)
        self.assertEqual(spp[-2],('disconnect',))
        # CSR address: LAP DDEEFF (big-endian word), UAP CC, pad, NAP AABB.
        self.assertEqual(spp[-1],('direct',0x4001,bytes.fromhex('00DDEEFFCC00AABB'),0))
        log=files['E:\\BTSPP.LOG']
        self.assertIn(b'ECHO PING 1',log)
        self.assertIn(b'connect -> 00000000',log)
        self.assertIn(b'[L1 A00 R00 C00 O0 S00] state changed',log)
        self.assertIn(b'[L0 A00 R00 C00 O0 S00] disconnect -> ',log)
        self.assertIn('ECHO PING 1',calls['texts'])
        self.assertIn(b'event 100C0004 00000000 00000000 00000000',files['E:\\BTSPP.LOG'])
        event(0xf022)
        self.assertEqual(spp[-1],('release',))
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_http_over_bluetooth_through_the_proxy_never_overflows_the_fifo(self):
        # NETTEST through the loader with "Интернет через ПК" switched on
        # (patches/bt_net.c), the firmware SPP replaced by a model of its 5120-byte
        # receive FIFO, tools.bt_proxy.Proxy behind it and a local HTTP server
        # whose answer is larger than the window.
        import socketserver,threading
        from tools.bt_proxy import Proxy
        body=bytes(range(256))*80
        answer=b'HTTP/1.0 200 OK\r\nContent-Length: %d\r\n\r\n'%len(body)+body
        requests=[]
        class Handler(socketserver.BaseRequestHandler):
            def handle(self):
                requests.append(self.request.recv(4096));self.request.sendall(answer)
        server=socketserver.TCPServer(('127.0.0.1',0),Handler);port=server.server_address[1]
        threading.Thread(target=server.serve_forever,daemon=True).start()
        self.addCleanup(server.server_close);self.addCleanup(server.shutdown)
        program=compile_native(ROOT/'apps/card_nettest.c')
        # Settings as saved by the settings window: on, this computer.
        address=bytes.fromhex('CE67F5F67D34')
        settings=struct.pack('>4I',0x42544e31,0,1,0)+address+bytes(2)+'PC'.encode('utf-16-be').ljust(44,b'\0')
        files={'E:\\APPS.LST':b'DEMO.GO1\r\n','E:\\DEMO.GO1':program,'E:\\APPS\\BTNET.CFG':settings}
        event,calls=self.fixture(program,files=files,budget=3000000)
        uc=self.last_uc;spp=0x04383574;fifo=5120;log=[];peak=[0];writes=[]
        # The Static Byte Heap (its buffers are allocated once, from there).
        uc.mem_write(0x042c4cc0,struct.pack('>8I',0x42595445,0,0,0,0,0,0x04100000,0x80000))
        uc.mem_write(0x04100000,struct.pack('>II',0x04180000,0xffffeeee))
        def word(offset):return struct.unpack('>I',bytes(uc.mem_read(spp+offset,4)))[0]
        def set_word(offset,value):uc.mem_write(spp+offset,struct.pack('>I',value))
        # The firmware receive path (SPP_handleDataInd 0x5f4e32, FIFO write
        # 0x5f463c): RFCOMM chunks of varying size; a chunk that does not fit
        # before the end of the FIFO goes to its start (the tail is dropped),
        # then the data callback gets {0x100c0002, status, length, FIFO base}.
        # Chunks are delivered between CPU runs: the callback is guest code.
        pending=[];outstanding=[];sizes=[300,17,127,1,250,64,199,3];wraps=[0]
        def to_phone(data):
            while data:
                size=sizes[len(pending)%len(sizes)]
                pending.append(data[:size]);data=data[size:]
        def deliver():
            while pending:
                chunk=pending.pop(0);w,r=word(0x10),word(0x14)
                while outstanding and r in [p+n for p,n in outstanding]:  # what the phone has taken
                    outstanding.pop(0)
                pos=w if w+len(chunk)<fifo else 0
                wraps[0]+=pos==0 and w>0
                if pos==0 and w+len(chunk)>=fifo:
                    self.assertLess(len(chunk),r,'no room at the start: the firmware drops the chunk')
                if outstanding and pos<=r and r!=w:
                    self.assertLessEqual(pos+len(chunk),r,'the chunk overwrote unread data')
                uc.mem_write(spp+0x60+pos,chunk);set_word(0x10,pos+len(chunk))
                outstanding.append((pos,len(chunk)))
                peak[0]=max(peak[0],sum(n for _,n in outstanding))
                callback=word(0x18)
                if callback:
                    uc.mem_write(0x04002000,struct.pack('>IIII',0x100c0002,0,len(chunk),spp+0x60))
                    uc.reg_write(UC_ARM_REG_R0,0x04002000);uc.reg_write(UC_ARM_REG_SP,0x4000d000)
                    uc.reg_write(UC_ARM_REG_LR,0x4000f001);uc.reg_write(UC_ARM_REG_CPSR,0x2f3)
                    uc.emu_start(callback,0x4000f000,count=10000)
        proxy=Proxy(to_phone,log.append,resolve=lambda host:'127.0.0.1',redirect=lambda target:('127.0.0.1',port))
        self.addCleanup(proxy.close_all)
        kinds=[];handle=proxy.handle
        def counting(kind,ident,payload):kinds.append(kind);handle(kind,ident,payload)
        proxy.handle=counting
        def firmware(uc,pc,size,_):
            r0,r1=uc.reg_read(UC_ARM_REG_R0),uc.reg_read(UC_ARM_REG_R0+1);result=0
            if pc==0x2474f2:
                self.assertEqual(bytes(uc.mem_read(r0,6)),address)
                uc.mem_write(spp,b'\1')  # linked
            elif pc==0x247578:
                # One message at a time, never longer than maxMsgSize (+0x38): the
                # firmware sends the start of its buffer again for longer writes.
                self.assertEqual(word(0xc),0,'write while the previous one is pending')
                self.assertLessEqual(r1,127)
                set_word(0xc,r1);writes.append(r1)
                proxy.feed(bytes(uc.mem_read(r0,r1)));result=r1
            elif pc==0x2475be:self.fail('Read_FIFO wraps on its own: the loader takes chunks itself')
            elif pc==0x247530:log.append('callback');set_word(0x18,r0)
            elif pc==0x247556:log.append('release')
            uc.reg_write(UC_ARM_REG_R0,result)
            uc.reg_write(UC_ARM_REG_PC,uc.reg_read(UC_ARM_REG_LR))
        for pc in (0x2474da,0x2474f2,0x247578,0x2475be,0x247530,0x247556):
            uc.hook_add(UC_HOOK_CODE,firmware,begin=pc,end=pc)
        uc.mem_write(spp,bytes(0x60));set_word(4,1)  # activated with role 1, as after boot
        set_word(0x38,127)  # maxMsgSize
        # Seen on the phone: the FIFO keeps what came after the last program
        # stopped reading, an old HELLO answer and the middle of an old page.
        # It must not count as the answer to the new HELLO.
        from tools.bt_proxy import frame
        to_phone(frame(0x81,0,b'GO1BT\x01')+b'x-frame-options: DENY\r\n'*40);deliver()
        event(0xf021);event(0xfa1b)
        stalled=False
        def run(runs):
            nonlocal stalled
            for _ in range(400):
                event(0xf020,param=0x04001000);deliver();proxy.poll(0.005);deliver()
                set_word(0xc,0)  # the firmware has sent the last message
                if not stalled and any(t=='Receiving...' for t in calls['texts']):
                    # The phone stops reading for a while: the proxy must stop at the window.
                    stalled=True
                    for _ in range(40):proxy.poll(0.005);deliver()
                if calls['texts'].count('Done')>=runs or any('failed' in t for t in calls['texts']):break
        run(1)
        # OK repeats the request on the same link (it hung on the phone after one page).
        event(0xfa1b);run(2)
        texts=calls['texts']
        self.assertEqual(texts.count('Done'),2,texts[-6:])
        self.assertEqual(len(requests),2)
        self.assertIn(('E:\\APPS\\BTNET.CFG',0x31),calls['opens'])  # settings read from the card
        self.assertIn(b'proxy answered: ready',files['E:\\BTNET.LOG'])
        self.assertIn(b'old data dropped',files['E:\\BTNET.LOG'])
        self.assertNotIn(b'lost',files['E:\\BTNET.LOG'])  # no chunk the firmware had to drop
        self.assertNotIn(b'bad frame',files['E:\\BTNET.LOG'])
        self.assertIn('Done',texts,texts[-6:])
        self.assertIn(str(len(answer)),texts)
        self.assertIn('HTTP/1.0 200 OK',texts)
        self.assertTrue(requests[0].startswith(b'GET / HTTP/1.0\r\nHost: example.org'))
        # 20 KB through a 1 KB window: the phone gave it back many times.
        self.assertGreaterEqual(kinds.count(6),len(answer)//1024)
        self.assertTrue(stalled)
        self.assertGreater(wraps[0],3)  # chunks went to the start of the FIFO several times
        self.assertGreater(peak[0],1000)
        self.assertLessEqual(peak[0],1024+4*3)
        event(0xf022)
        # The callback is in ROM: registered once, kept for later programs.
        self.assertEqual(log.count('callback'),1);self.assertNotIn('release',log)

    def test_title_replaces_the_file_name_in_the_list(self):
        program=compile_native(ROOT/'apps/card_native.c',icon=ROOT/'jvm/phone_main.png',title='Тест: Ява')
        self.assertEqual(struct.unpack_from('>II',program,24)[1],struct.unpack_from('>I',program,24)[0]-2-9*2)
        event,calls=self.fixture(program)
        event(0xf021)
        self.assertIn('Тест: Ява',calls['texts'])
        self.assertNotIn('DEMO.GO1',calls['texts'])
        self.assertIn('SECOND.GO1',calls['texts'])    # bytecode program: file name
        self.assertEqual(event(0xfa1b)['status'],0)
        title=struct.unpack_from('>I',program,28)[0]
        for chars in (0,25):
            broken=bytearray(program);struct.pack_into('>H',broken,title,chars)
            with self.subTest(chars=chars):
                event,calls=self.fixture(bytes(broken))
                event(0xf021)
                self.assertIn('DEMO.GO1',calls['texts'])
                self.assertEqual(event(0xfa1b)['status'],5)

    def test_invalid_native_programs_are_rejected(self):
        program=compile_native(ROOT/'apps/card_native.c')
        length=struct.unpack_from('>I',program,8)[0]
        broken=[program[:-1],bytearray(program),bytearray(program),bytearray(program)]
        struct.pack_into('>I',broken[1],16,0)                 # ARM-mode entry
        struct.pack_into('>I',broken[2],32+length,2)          # unaligned relocation
        struct.pack_into('>I',broken[3],32+length,length)     # relocation outside the image
        for data in broken:
            with self.subTest(data=len(data)):
                event,calls=self.fixture(bytes(data))
                event(0xf021);result=event(0xfa1b)
                self.assertEqual((result['status'],result['code']),(5,0))
                event(0xf022)
                self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_original_launch_entry_tail_calls_direct_game_window(self):
        event,calls=self.fixture(assemble('halt'))
        event(0,0x60eee9)
        self.assertEqual(calls['creates'],[(0x70d150,0)])

    def test_external_program_handles_events_and_frees_on_close(self):
        program=assemble((ROOT/'apps/card_demo.go1asm').read_text())
        event,calls=self.fixture(program)
        selector=event(0xf021)
        self.assertEqual(selector['catalog_state']['names'],['DEMO.GO1','SECOND.GO1'])
        first=event(0xfa1b)
        self.assertEqual((first['status'],first['r0'],first['r1']),(0,72,80))
        self.assertEqual(event(0xfa04)['r0'],76)
        self.assertEqual(event(0xfa02)['r1'],84)
        reset=event(0xfa1b)
        self.assertEqual((reset['r0'],reset['r1']),(72,80))
        self.assertIn('FROM SD CARD',calls['texts'])
        self.assertEqual(calls['closed'],3)  # an icon probe per program, the load
        self.assertEqual(event(0xf022)['code'],0)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))

    def test_missing_truncated_and_invalid_file_return_without_running(self):
        valid=assemble('halt')
        for data,missing,short,status in ((valid,True,False,1),(b'x',False,False,2),
                                          (valid,False,True,4),(b'BAD!'+valid[4:],False,False,5)):
            with self.subTest(status=status):
                files={'E:\\DEMO.GO1':data,'E:\\SECOND.GO1':assemble((ROOT/'apps/card_second.go1asm').read_text())}
                event,calls=self.fixture(data,False,short,files=files)
                event(0xf021)
                if missing:files.pop('E:\\DEMO.GO1')  # listed, then removed from the card
                result=event(0xfa1b)
                self.assertEqual(result['status'],status)
                self.assertEqual(result['code'],0)
                # One icon probe per program, then the load (no close when the open fails).
                self.assertEqual(calls['closed'],2 if missing else 3)

    def test_vm_budget_invalid_op_and_bounds(self):
        event,calls=self.fixture(assemble('forever: jmp forever'))
        event(0xf021);result=event(0xfa1b)
        self.assertEqual((result['status'],result['steps']),(8,512))
        for offset,value in ((16,255),(17,8),(19,1),(23,99)):
            invalid=bytearray(assemble('jmp 0'));invalid[offset]=value
            event,_=self.fixture(bytes(invalid))
            event(0xf021);self.assertEqual(event(0xfa1b)['status'],5)
        event,calls=self.fixture(assemble('set r0 170\nset r1 170\nset r2 50\nset r3 50\nset r4 65535\nrect r0\nhalt'))
        event(0xf021);self.assertEqual(event(0xfa1b)['status'],9)
        self.assertEqual(calls['rects'][-1],((170<<16)|170,(175<<16)|175,65535))

    def test_switching_two_apps_and_refresh_releases_all_allocations(self):
        event,calls=self.fixture(assemble((ROOT/'apps/card_demo.go1asm').read_text()))
        event(0xf021);first=event(0xfa1b)
        self.assertEqual(first['mode'],1)
        menu=event(0xfa17)
        self.assertEqual((menu['mode'],menu['code']),(0,0))
        self.assertEqual(event(0xfa02)['catalog_state']['selected'],1)
        second=event(0xfa1b)
        self.assertEqual((second['r0'],second['r1']),(48,64))
        self.assertNotEqual(first['checksum'],second['checksum'])
        event(0xfa17);event(0xfa16);closed=event(0xf022)
        self.assertEqual(closed['catalog'],0)
        self.assertEqual(sorted(calls['freed']),sorted(calls['allocated']))
        self.assertIn((0,(175<<16)|195,0),calls['rects'])

    def test_selector_lists_the_apps_folder_and_the_root_sorted(self):
        files={f'E:\\APP{i:02d}.GO1':b'' for i in (11,3,0,7,1,2,4,5,6,8,9,10)}
        files.update({'E:\\APPS\\opera mini.go1':b'','E:\\APPS\\Browser.GO1':b'','E:\\NOTES.TXT':b'',
                      'E:\\APPS\\README.TXT':b'','E:\\APPS\\'+'x'*45+'.GO1':b''})  # too long for the path
        event,calls=self.fixture(b'',files=files)
        result=event(0xf021)
        names=[f'APP{i:02d}.GO1' for i in range(12)]+['Browser.GO1','opera mini.go1']
        self.assertEqual(result['catalog_state']['names'],names)
        self.assertEqual(result['catalog_state']['paths'][-2:],['E:\\APPS\\Browser.GO1','E:\\APPS\\opera mini.go1'])
        self.assertEqual(result['status'],0)
        for _ in range(13):result=event(0xfa02)
        self.assertEqual(result['catalog_state']['selected'],13)
        self.assertIn('opera mini.go1',calls['texts'])
        self.assertEqual(len(calls['find_closed']),2)  # both searches are closed

    def test_selector_keeps_at_most_32_programs_and_says_where_to_put_them(self):
        event,_=self.fixture(b'',files={f'E:\\APPS\\P{i:02d}.GO1':b'' for i in range(40)})
        self.assertEqual(event(0xf021)['catalog_state']['names'],[f'P{i:02d}.GO1' for i in range(32)])
        event,calls=self.fixture(b'',files={'E:\\DEMO.BIN':b''})
        self.assertEqual(event(0xf021)['catalog_state']['count'],0)
        self.assertIn('E:\\APPS\\*.GO1',calls['texts'])

    def test_more_pages_show_page_number_and_scroll_bar(self):
        event,calls=self.fixture(b'',files={f'E:\\APPS\\P{i:02d}.GO1':b'' for i in range(14)})
        event(0xf021)
        self.assertIn('1/3',calls['texts'])
        self.assertIn((172<<16|32,(174<<16)|171,0x2104),calls['rects'])  # the track
        for _ in range(6):event(0xfa02)
        self.assertIn('2/3',calls['texts'])
        event,calls=self.fixture(b'',files={f'E:\\APPS\\P{i:02d}.GO1':b'' for i in range(6)})
        event(0xf021)
        self.assertFalse([t for t in calls['texts'] if '/' in t])  # one page: no number

    def test_opening_the_window_leaves_sokoban_ram_alone(self):
        # Sokoban's own open (0x60f74e on 0xf021) clears its RAM to 0x0438918c,
        # where bt_net.c keeps the Bluetooth settings and the BtNet pointer.
        event,calls=self.fixture(assemble((ROOT/'apps/card_demo.go1asm').read_text()))
        self.last_uc.mem_write(0x04388fa4,b'BTN1')
        event(0xf021)
        self.assertNotIn(0xf021,calls.get('sokoban',[]))
        self.assertEqual(bytes(self.last_uc.mem_read(0x04388fa4,4)),b'BTN1')

    def test_red_key_ends_any_program(self):
        program=compile_native(ROOT/'apps/card_native.c')  # it does not handle the red key itself
        event,calls=self.fixture(program)
        event(0xf021);event(0xfa1b)
        back=event(0xfa18)
        self.assertEqual((back['mode'],back['status']),(0,0))
        self.assertEqual(event(0xfb18)['mode'],0)  # its release stays in the list
        event(0xfa1b);self.assertEqual(event(0xfb18)['mode'],0)  # a lone release ends it too
        event,calls=self.fixture(assemble((ROOT/'apps/card_demo.go1asm').read_text()))
        event(0xf021);self.assertEqual(event(0xfa1b)['mode'],1)
        self.assertEqual(event(0xfa18)['mode'],0)


if __name__=='__main__':unittest.main()
