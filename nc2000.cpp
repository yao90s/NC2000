#include "nc2000.h"
#include "comm.h"
#include "ram.h"
#include "state.h"
#include "cpu.h"
#include "mem.h"
#include "io.h"
#include "rom.h"
#include "nor.h"
#include "nand.h"
#include <SDL2/SDL.h>
#include <SDL_timer.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include "sound.h"
#include "compare/c6502.h"
#include "console.h"
#include "iv_uart.h"
#include "cmd.h"
#include "key_new.h"
#include "dsp061_bridge.h"
extern WqxRom nc2k_rom;

nc2k_states_t nc2k_states;

/* RunTimeSlice()'s time-base carry accumulator (see RunTimeSlice). */
static int64_t cycle_carry = 0;

void save_state(string file_name){
	if(file_name.empty()) file_name=nc2k_rom.statesPath;
	else file_name+=".state";
	FILE* file = fopen(file_name.c_str(), "wb");
	if (file == NULL) {
		printf("states file %s open failed, skip saving!\n", nc2k_rom.statesPath.c_str());
		return;
	}
	fwrite(&nc2k_states.SAVE_STATE_BEGIN, 1, &nc2k_states.SAVE_STATE_END-&nc2k_states.SAVE_STATE_BEGIN, file);
	fflush(file);
	fclose(file);
	printf("state saved to file %s!!\n",file_name.c_str());
}

void delete_state(string file_name){
	if(file_name.empty()) file_name=nc2k_rom.statesPath;
	else file_name+=".state";
	if(remove(file_name.c_str())==0){
		printf("state file %s deleted!\n",file_name.c_str());
	}else{
		printf("state file %s not exist or no permission to delete!\n",file_name.c_str());
	}
}

void load_state(){
	FILE* file = fopen(nc2k_rom.statesPath.c_str(), "rb");
	if (file == NULL) {
		printf("states file %s open failed, skip loading!\n", nc2k_rom.statesPath.c_str());
		return;
	}
	int ret=fread(&nc2k_states.SAVE_STATE_BEGIN, 1, &nc2k_states.SAVE_STATE_END-&nc2k_states.SAVE_STATE_BEGIN, file);
	fclose(file);
	printf("loaded states from %s, ret=%d\n", nc2k_rom.statesPath.c_str(),ret);
	//super_switch();

	if(nc2k_states.target_cycles==0){
		//if target_cycles is not set, initialize it to the current cycles
		// this keeps save format backward compatible
		// this code can be dropped in future for simplicity
		printf("using current cycles as target_cycles!\n");
		nc2k_states.target_cycles = nc2k_states.cycles;
	}
}

void LoadNC2k(){
	nc2k_states.init(); //fix re-run issue on emscripten version
	clear_cmds();
	clear_nand_status();
	clear_iv();

	init_keyitems();

	init_io(); //for old io implemet only
	
	void CreateHotlinkMapping();
	CreateHotlinkMapping();

	init_nor();
	if(pc1000mode||nc1020mode) {
		init_rom();
	}
	if(nc2000mode||nc3000mode) {
		read_nand0_file();
		read_nand_file();
	}

	init_mem();

	if(nc1020mode){
		ram_io[0x0b]=0x01;
	}

	//reset_cpu_states();
	initalize_illegal_op_tables();
	init_cpu_new();

	if(nc2000mode||nc3000mode){
		//nc3000c-lee has it but seems like no need?
		//ram_io[0x18]=0x20;
	}

	if(nc3000mode){
		/* start the SPCE061A speech coprocessor before the main firmware runs:
		 * the NC3000 BIOS talks to it during boot (0xBB handshake etc.) */
		nc3_dsp_boot();
	}

	if(enable_load_state){
		load_state();
		if(nc2000mode||nc3000mode){
			void sync_time_2000();
			if(enable_auto_time_sync) sync_time_2000();
		}
		if(nc1020mode){
			void sync_time_1020();
			if(enable_auto_time_sync) sync_time_1020();
		}
	}

	super_switch();

	if(enable_load_state&&reset_after_load_state){
		void set_warm_reset_flag();
		set_warm_reset_flag();
		void warm_reset();
		warm_reset();
	}
}

void SaveNC2kIfNeed(){
    if(save_flash_on_exit){
      save_flash("");
    }
    if(save_state_on_exit){
      save_state("");
    }
}

static unsigned short &lcdbuffaddr = nc2k_states.lcdbuffaddr;
static unsigned short &lcdbuffaddrmask = nc2k_states.lcdbuffaddrmask;
bool is_grey_mode(){
	if(console_on) return false;

	unsigned short lcd_addr = lcdbuffaddr&lcdbuffaddrmask;
	//printf("lcdaddr=%x\n",lcd_addr);
	//fflush(stdout);
	if(nc2000mode||nc3000mode||nc1020mode)
		return lcd_addr==0x1380;
	return false;
}
bool CopyLcdBuffer(uint8_t* buffer){
    unsigned short lcd_addr = lcdbuffaddr&lcdbuffaddrmask;
	if (lcd_addr == 0) return false;

	if (getenv("NC3_DBG") && (nc2000mode||nc3000mode) && !is_grey_mode()) {
		static uint64_t last = 0;
		uint64_t s = nc2k_states.cycles / (uint64_t)CYCLES_SECOND;
		if (s != last) {
			last = s;
			int nz = 0; for (int i = 0; i < 1600; i++) if (ram_buff[0x19c0 + i]) nz++;
			int nz2 = 0; for (int i = 0; i < 1600; i++) if (ram_buff[lcd_addr + i]) nz2++;
			printf("[lcd] t=%llus addr=%04X nz@19c0=%d nz@addr=%d lcden=%d lcdon=%d\n",
			       (unsigned long long)s, (unsigned)lcd_addr, nz, nz2,
			       (int)nc2k_states.lcden, (int)nc2k_states.lcdon);
			fflush(stdout);
		}
	}

	if(nc1020mode){
		if(!is_grey_mode()){
			memcpy(buffer, ram_buff + lcd_addr, 1600 );
		}else{
			memcpy(buffer, ram_buff + lcd_addr, 1600 *2);
		}
		return true;;
	}
	else if(nc2000mode||nc3000mode){
		if(!is_grey_mode()){
			//TODO: cannot use lcd_addr, it has some offset
			//// 应该是lcdaddr io哪里没有模拟好。 如果lcd end addr不是(1fff,0fff,...)可能应该忽略lcd_addr的设置
			memcpy(buffer, ram_buff + 0x19c0, 1600 );
		}else{
			memcpy(buffer, ram_buff + lcd_addr, 1600 *2);
		}
		return true;
	}else{
		memcpy(buffer, ram_buff + lcd_addr, 1600);
		return true;
	}
	assert(false);
}

void RunTimeSlice(uint32_t time_slice) {
	uint32_t new_cycles = time_slice * CYCLES_MS;

	if(!fast_forward) {
		new_cycles= new_cycles * speed_multiplier;
	}else if(fast_forward_limit==0){
		new_cycles= new_cycles*1;
	}else{
		new_cycles= new_cycles * fast_forward_limit;
	}

	/*
	 * Main-CPU time-base compensation (ported from the old NC3000 tree,
	 * docs/NC3000模拟器_改造计划.md §14):
	 * cpu_run3() executes in cpu_batch (= 64 cycles) batches, so a
	 * RunTimeSlice(1) that wants 10240 cycles overshoots by ~25 cycles on
	 * average (measured: one slice = 10265 cycles = 0.24% fast, so the clock
	 * drifts over a long run).  Subtract the previous slice's overshoot from
	 * this slice; the long-term rate is then exactly CYCLES_MS.
	 */
	if (cycle_carry > 0) {
		uint64_t sub = (cycle_carry > (int64_t)new_cycles) ? new_cycles : (uint64_t)cycle_carry;
		new_cycles -= (uint32_t)sub;
	} else if (cycle_carry < 0) {
		new_cycles += (uint32_t)(-cycle_carry);
	}
	if (new_cycles == 0) new_cycles = 1;      /* always run a little, so no dead loop */

	u64_t target_cycles = nc2k_states.cycles + new_cycles;
	u64_t cycles_at_entry = nc2k_states.cycles;
	u64_t next_audio_pump = cycles_at_entry + CYCLES_MS;

	while (nc2k_states.cycles < target_cycles && !reload_pending) {
		if(cpu_loop_version == CPU_RUN1){
			cpu_run();
		}else if (cpu_loop_version == CPU_RUN2){
			cpu_run2();
		}else if (cpu_loop_version == CPU_RUN3){
			cpu_run3();
		}else{
			assert(false);
		}
		// Beeper edges are timestamped at the I/O write. Batch the host
		// queue transfers, even when a caller requests a long slice.
		if (!nc3000mode || nc2k_states.cycles >= next_audio_pump ||
		    nc2k_states.cycles >= target_cycles) {
			post_cpu_run_sound_handling();
			next_audio_pump = nc2k_states.cycles + CYCLES_MS;
		}
	}

	cycle_carry = (int64_t)(nc2k_states.cycles - cycles_at_entry) - (int64_t)new_cycles;

	if(nc3000mode){
		/* Keep the 061 in step with the main CPU: its crystal is a fixed
		 * 49.152 MHz, so it needs 49152000/CYCLES_SECOND instructions per main
		 * cycle (9.65 MHz -> 5.092...).  Extra time is handed to it from inside
		 * the UART polling (nc3_dsp_rx_ready), so a slow 061 never deadlocks the
		 * firmware. */
		u64_t ran = nc2k_states.cycles - cycles_at_entry;
		nc3_dsp_run(nc3_dsp_insns_for(ran));
	}
}

void save_flash(string file){
	write_nand0_file(file);
	write_nand_file(file);
	SaveNor(file);
	printf("flash saved to file!!\n");
}

void nc2k_warm_reset(){

	uint8_t* ioReg=nc2k_states.ram_io;

	const int simple_warm_reset=true;
  if(simple_warm_reset){
	ioReg[0x05] &=0x1f;  //reset cks
	nc2k_states.speed_scaledown=1;
  } else {
    //0x00
    ioReg[0x00]=0;

    //0x01
    nc2k_states.inner_interrupt_control&=0xfc; //TMBIE TMAIE clear
    
    //0x02
    ////ioReg[0x02]=0;          //if reset both 0x02 and 0x03, on/off key will trigger cold reset
    
    //0x03
    ////ioReg[0x03]=0;

    //0x04
    nc2k_states.w04_b03_TBC &=0xf0;
    
    //0x05
    ioReg[0x05] &=0x1f;
    ioReg[0x05] &=0xf7;
    nc2k_states.lcdon=0;
    nc2k_states.speed_scaledown=1;

    //0x0a
    ioReg[0x0a] &=0xe0;
    
    //0x0b
    ioReg[0x0b]&=0xfd;
    nc2k_states.lcden=0;

    //0x0c
    ioReg[0x0c]&=0xfc;
    nc2k_states.w0c_b67_TMODESL =0;
    nc2k_states.w0c_b45_TM0S =0;
    nc2k_states.w0c_b23_TM1S = 0;
    nc2k_states.w0c_b345_TMS = 0;

    //0x0d
    ioReg[0x0d]&=0xf8;

    //0x14
    ioReg[0x14]=0;

    //0x19
    ioReg[0x19]=0xef;

    //0x1a
    ioReg[0x1a]=0;

    //0x1b
    ioReg[0x1b]=0;

    //0x1c
    ioReg[0x1c]&=0xbf;

    //0x1e
    ioReg[0x1e]=0;
  }

    super_switch();
}

void nc2k_cold_reset(){
    clear_cmds();
    clear_nand_status();
    clear_iv();//if this is put into warm_reset, alarm wakeup will not work correcly

    nc2k_warm_reset();

    //memset(ram_io,0,sizeof(nc2k_states.ram_io));
    //memset(ext_reg, 0, sizeof(nc2k_states.ext_reg));
    nc2k_states.reset();
    super_switch();
}
