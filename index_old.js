#! /usr/bin/env node

var os = require("os");
var child_process = require("child_process");
var sync = require("synchronize_f2");
var path = require("path");
var events = require("events");
var byline = require("byline2");
var device_getter = require("swsys-device-getter");
var spawn = require("swsys-spawn-proc");
var license = require("swsys-test-suite");

module.exports = new events.EventEmitter();
module.exports.name = require(path.resolve(__dirname, "package.json")).name;

module.exports.requirements = ["stand_alone", "no_time", "no_monitor"];

module.exports.args_config = {
  "output_dir": { alias: "o", default: "c:\\temp", describe: "Directory where to place output files." }
};

var config = require("swsys-config")(module.exports.name, {
  defaults: {
    "log_level": "debug",
    "bin": "run_fv.py",
    "bin_dir": "adbscripts"
  },
  args: {
    main: module === require.main,
    yargs: function(yargs) {
      return yargs.options(module.exports.args_config)
      .help("h")
      .alias("h","help")
      .argv;
    }
  }
});

var log = require("swsys-logger")(module.exports.name, config.config.log_level);

// flag to signal test has stopped
var stop_test = false;

var get_binary_path = function () {
  var bin_path = path.resolve(__dirname, "bin", config.config.bin_dir, config.config.bin);
  log.debug("bin_path: "+bin_path);
  return bin_path;
};

var stop_test_listener = function() {
  log.debug(module.exports.name+" event_bus stop_test seen");
  stop_test = true;
};

module.exports.start_test = function (dev, event_bus, args, callback) {
  stop_test = false;

  if (event_bus) {
    event_bus.on("stop_test", stop_test_listener);
  }

  config.args = args || config.args;
  callback = callback || function() {}; // callback is optional for start_test

  log.debug("in start_test");
  sync.fiber(function() {
    if (!stop_test){
	  sync.await(license.license_check(sync.defer()));
      log.debug("run "+module.exports.name);
      log.info("calling flash validation python script");
      var unique_id = global.swsys_logger_singleton.unique_id;
      var cmd_str = "python -u "+get_binary_path()+" -s "+dev.adb_id+" -o "+config.args.output_dir+"/"+unique_id+ " -Q -k";
      log.debug("cmd_str: "+cmd_str);

      sync.await(spawn.run({
        data: function (data) {
          log.info(data.trim());
        },
        error: function (data) {
          log.info(data.trim());
        }
      }, cmd_str, sync.defer()));
    }
  }, function() {
    if (event_bus) {
      event_bus.removeListener("stop_test", stop_test_listener);
    }

    module.exports.emit("test_complete", module.exports.name);
    callback(null);
  });
};

// handle command line usage
if (require.main === module) {
  log.debug(module.exports.name+" run from the cmd window");

  sync.fiber(function() {
    try {
      var dev = sync.await(device_getter.get_one(sync.defer()));
      sync.await(module.exports.start_test(dev, null, null, sync.defer()));
    } catch (err) {
      log.error(err.message);
      log.debug(err)
    }
  });
}
