package P65816;

// 52 bits
typedef struct packed {
  logic [2:0] stateCtrl;
  logic [2:0] addrBus;
  logic [1:0] addrInc;
  logic [2:0] loadP;
  logic [1:0] loadT;
  logic [1:0] muxCtrl;
  logic [7:0] addrCtrl;
  logic [2:0] loadPC;
  logic [2:0] loadSP;
  logic [2:0] regAXY;
  logic [1:0] loadDKB;
  logic [5:0] busCtrl;
  logic [4:0] ALUCtrl;
  logic [1:0] byteSel;
  logic [2:0] outBus;
  logic [1:0] va;
} MicroInst_r;

// 8 bits
typedef struct packed {
  logic [2:0] fstOp; // [7:5]
  logic [2:0] secOp; // [4:2]
  logic fc;          // [1]   
  logic w16;         // [0]
} ALUCtrl_r;

// 55 bits
typedef struct packed {
  ALUCtrl_r ALU_CTRL;
  logic [2:0] STATE_CTRL;   // stateCtrl  [51:49]
  logic [2:0] ADDR_BUS;     // addrBus    [48:46]
  logic [1:0] ADDR_INC;     // addrInc    [45:44]
  logic [1:0] IND_CTRL;     // muxCtrl    [38:37]
  logic [7:0] ADDR_CTRL;    // addrCtrl   [36:29]
  logic [2:0] LOAD_PC;      // loadPC     [28:26]
  logic [2:0] LOAD_SP;      // loadSP     [25:23]
  logic [2:0] LOAD_AXY;     // regAXY     [22:20]
  logic [2:0] LOAD_P;       // loadP      [43:41]
  logic [1:0] LOAD_T;       // loadT      [40:39]
  logic [1:0] LOAD_DKB;     // loadDKB    [19:18]
  logic [5:0] BUS_CTRL;     // busCtrl    [17:12]
  logic [1:0] BYTE_SEL;     // byteSel    [6:5]
  logic [2:0] OUT_BUS;      // outBus     [4:2]
  logic [1:0] VA;           // va         [1:0]
} MCode_r;

endpackage
