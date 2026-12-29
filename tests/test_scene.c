// Prints what a QML test file computed about itself; run.sh compares it with the output of a real Qt.
#include "host.h"
#include "scene.h"
extern void item_shutdown(void);
int main(int argc, char** argv) {
	loop_init();
	engine_init();
	reg_qtcore();
	reg_item();
	reg_text();
	reg_palette();
	reg_image();
	reg_anim();
	reg_input();
	reg_views();
	reg_shape();
	reg_controls();
	void reg_particles(void), reg_dialogs(void);
	reg_particles();
	reg_dialogs();
	void reg_tableview(void);
	reg_tableview();
	void reg_sprite(void);
	reg_sprite();
	void reg_worker(void);
	reg_worker();
	void reg_quick_extra(void);
	reg_quick_extra();
	reg_widgets();
	reg_objmodel();
	void reg_models_extra(void);
	reg_models_extra();
	void reg_pathview(void);
	reg_pathview();
	void reg_xmlmodel(void);
	reg_xmlmodel();
	reg_folderlist();
	reg_qtcore_settings();
	loop_set_idle(scene_polish);
	QObj* o = host_load(argv[1]);
	host_run(argc > 2 ? atof(argv[2]) : 100);
	int n = host_print_results(o);
	fflush(stdout); // still visible if the shutdown checks abort
	obj_destroy(o);
	item_shutdown();
	engine_shutdown();
	fflush(stdout);
	return n == 0;
}
