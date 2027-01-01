// SPDX-License-Identifier: AGPL-3.0-only
// Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md

#include "Bluez.h"

#include <dbus/dbus.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <vector>

namespace bluez
{
	namespace
	{
		const char* const Service = "org.bluez";
		const char* const PowerCharacteristic = "00001525-1212-efde-1523-785feabcd124";
		constexpr uint16_t ValveCompany = 0x055D;

		// only what is needed of the properties of an object
		struct Object
		{
			bool adapter = false, device = false, characteristic = false;
			bool powered = false, connected = false, resolved = false, heard = false;
			std::string address, name, uuid;
			int rssi = 0;
			int power = -1;
		};
		using Objects = std::map<std::string, Object>;

		struct Message
		{
			DBusMessage* m = nullptr;
			explicit Message(DBusMessage* message) : m(message) {}
			~Message() { if (m) dbus_message_unref(m); }
			Message(const Message&) = delete;
			explicit operator bool() const { return m != nullptr; }
		};

		class Bus
		{
		public:
			Bus()
			{
				dbus_threads_init_default();
				connection = dbus_bus_get_private(DBUS_BUS_SYSTEM, nullptr);
				if (connection)
					dbus_connection_set_exit_on_disconnect(connection, false);
			}
			~Bus()
			{
				if (!connection)
					return;
				dbus_connection_close(connection);
				dbus_connection_unref(connection);
			}
			Bus(const Bus&) = delete;

			// without starting the service, that would block for a long time on a computer without Bluetooth
			DBusMessage* call(DBusMessage* request, int milliseconds, std::string* failure = nullptr)
			{
				Message sent(request);
				if (!connection || !request)
					return nullptr;
				dbus_message_set_auto_start(request, false);
				DBusError error;
				dbus_error_init(&error);
				DBusMessage* reply = dbus_connection_send_with_reply_and_block(connection, request, milliseconds, &error);
				if (failure)
					*failure = error.name ? error.name : "";
				dbus_error_free(&error);
				return reply;
			}

			DBusMessage* call(const std::string& path, const char* interface, const char* method, int milliseconds, std::string* failure = nullptr)
			{
				return call(dbus_message_new_method_call(Service, path.c_str(), interface, method), milliseconds, failure);
			}

			bool objects(Objects& out);

		private:
			DBusConnection* connection = nullptr;
		};

		std::string Text(DBusMessageIter& i)
		{
			const int type = dbus_message_iter_get_arg_type(&i);
			if (type != DBUS_TYPE_STRING && type != DBUS_TYPE_OBJECT_PATH)
				return "";
			const char* text = "";
			dbus_message_iter_get_basic(&i, &text);
			return text;
		}

		bool Yes(DBusMessageIter& i)
		{
			dbus_bool_t value = false;
			if (dbus_message_iter_get_arg_type(&i) == DBUS_TYPE_BOOLEAN)
				dbus_message_iter_get_basic(&i, &value);
			return value;
		}

		// runs for every entry of a dictionary, with the iterator at the value
		template <class Entry> void Each(DBusMessageIter& dictionary, Entry entry)
		{
			if (dbus_message_iter_get_arg_type(&dictionary) != DBUS_TYPE_ARRAY)
				return;
			DBusMessageIter items, item;
			dbus_message_iter_recurse(&dictionary, &items);
			for (; dbus_message_iter_get_arg_type(&items) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&items))
			{
				dbus_message_iter_recurse(&items, &item);
				DBusMessageIter key = item;
				if (dbus_message_iter_next(&item))
					entry(key, item);
			}
		}

		std::vector<uint8_t> Bytes(DBusMessageIter& i)
		{
			std::vector<uint8_t> out;
			if (dbus_message_iter_get_arg_type(&i) != DBUS_TYPE_ARRAY || dbus_message_iter_get_element_type(&i) != DBUS_TYPE_BYTE)
				return out;
			DBusMessageIter bytes;
			dbus_message_iter_recurse(&i, &bytes);
			for (; dbus_message_iter_get_arg_type(&bytes) == DBUS_TYPE_BYTE; dbus_message_iter_next(&bytes))
			{
				uint8_t b = 0;
				dbus_message_iter_get_basic(&bytes, &b);
				out.push_back(b);
			}
			return out;
		}

		void Property(Object& o, const std::string& name, DBusMessageIter& variant)
		{
			if (dbus_message_iter_get_arg_type(&variant) != DBUS_TYPE_VARIANT)
				return;
			DBusMessageIter value;
			dbus_message_iter_recurse(&variant, &value);
			if (name == "Powered")
				o.powered = Yes(value);
			else if (name == "Connected")
				o.connected = Yes(value);
			else if (name == "ServicesResolved")
				o.resolved = Yes(value);
			else if (name == "Address")
				o.address = Text(value);
			else if (name == "Name")
				o.name = Text(value);
			else if (name == "UUID")
				o.uuid = Text(value);
			else if (name == "RSSI" && dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_INT16)
			{
				dbus_int16_t rssi = 0;
				dbus_message_iter_get_basic(&value, &rssi);
				o.rssi = rssi;
				o.heard = true;
			}
			else if (name == "ManufacturerData")
				Each(value, [&](DBusMessageIter& key, DBusMessageIter& data)
				{
					dbus_uint16_t company = 0;
					if (dbus_message_iter_get_arg_type(&key) != DBUS_TYPE_UINT16 || dbus_message_iter_get_arg_type(&data) != DBUS_TYPE_VARIANT)
						return;
					dbus_message_iter_get_basic(&key, &company);
					DBusMessageIter inner;
					dbus_message_iter_recurse(&data, &inner);
					const std::vector<uint8_t> bytes = Bytes(inner);
					if (company == ValveCompany && bytes.size() >= 7)
						o.power = bytes[4];
				});
		}

		bool Bus::objects(Objects& out)
		{
			out.clear();
			Message reply(call("/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", 3000));
			DBusMessageIter root;
			if (!reply || !dbus_message_iter_init(reply.m, &root))
				return false;
			Each(root, [&](DBusMessageIter& path, DBusMessageIter& interfaces)
			{
				Object o;
				Each(interfaces, [&](DBusMessageIter& interface, DBusMessageIter& properties)
				{
					const std::string kind = Text(interface);
					bool* is = kind == "org.bluez.Adapter1" ? &o.adapter : kind == "org.bluez.Device1" ? &o.device
						: kind == "org.bluez.GattCharacteristic1" ? &o.characteristic : nullptr;
					if (!is)
						return;
					*is = true;
					Each(properties, [&](DBusMessageIter& name, DBusMessageIter& value) { Property(o, Text(name), value); });
				});
				if (o.adapter || o.device || o.characteristic)
					out[Text(path)] = o;
			});
			return true;
		}

		uint64_t Number(const std::string& address)
		{
			unsigned int b[6] = {};
			if (sscanf(address.c_str(), "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
				return 0;
			uint64_t out = 0;
			for (unsigned int part : b)
				out = out << 8 | (part & 0xff);
			return out;
		}

		void Option(DBusMessageIter& options, const char* name, int type, const char* signature, const void* value)
		{
			DBusMessageIter entry, variant;
			dbus_message_iter_open_container(&options, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
			dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
			dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, signature, &variant);
			dbus_message_iter_append_basic(&variant, type, value);
			dbus_message_iter_close_container(&entry, &variant);
			dbus_message_iter_close_container(&options, &entry);
		}

		bool Discover(Bus& bus, const std::string& adapter)
		{
			DBusMessage* filter = dbus_message_new_method_call(Service, adapter.c_str(), "org.bluez.Adapter1", "SetDiscoveryFilter");
			DBusMessageIter root, options;
			dbus_message_iter_init_append(filter, &root);
			dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &options);
			const char* transport = "le";
			dbus_bool_t repeat = true;
			Option(options, "Transport", DBUS_TYPE_STRING, "s", &transport);
			Option(options, "DuplicateData", DBUS_TYPE_BOOLEAN, "b", &repeat);
			dbus_message_iter_close_container(&root, &options);
			Message set(bus.call(filter, 3000));
			std::string failure;
			Message started(bus.call(adapter, "org.bluez.Adapter1", "StartDiscovery", 5000, &failure));
			return started || failure == "org.bluez.Error.InProgress";
		}

		const char* Exchange(Bus& bus, const std::string& path, int value, int& raw)
		{
			DBusMessage* request = dbus_message_new_method_call(Service, path.c_str(), "org.bluez.GattCharacteristic1", value < 0 ? "ReadValue" : "WriteValue");
			DBusMessageIter root, options;
			dbus_message_iter_init_append(request, &root);
			if (value >= 0)
			{
				DBusMessageIter bytes;
				const uint8_t b = static_cast<uint8_t>(value);
				dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "y", &bytes);
				dbus_message_iter_append_basic(&bytes, DBUS_TYPE_BYTE, &b);
				dbus_message_iter_close_container(&root, &bytes);
			}
			dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &options);
			const char* confirmed = "request";
			if (value >= 0)
				Option(options, "type", DBUS_TYPE_STRING, "s", &confirmed);
			dbus_message_iter_close_container(&root, &options);

			Message reply(bus.call(request, 6000));
			if (!reply)
				return value < 0 ? "state read failed" : "write rejected (old firmware?)";
			DBusMessageIter answer;
			if (value < 0 && dbus_message_iter_init(reply.m, &answer))
			{
				const std::vector<uint8_t> bytes = Bytes(answer);
				if (!bytes.empty())
					raw = bytes[0];
			}
			return nullptr;
		}
	}

	bool Scanner::start(std::function<void(const Heard&)> listener)
	{
		stop();
		auto bus = std::make_shared<Bus>();
		Objects all;
		std::string adapter;
		if (bus->objects(all))
			for (const auto& [path, o] : all)
				if (o.adapter && o.powered && adapter.empty())
					adapter = path;
		if (adapter.empty() || !Discover(*bus, adapter))
			return false;

		quit = false;
		thread = std::thread([this, bus, adapter, listener]
		{
			Objects seen;
			std::unique_lock<std::mutex> lock(mutex);
			// the discovery belongs to the connection, it is over as soon as that closes
			for (int round = 0; !wake.wait_for(lock, std::chrono::seconds(1), [this] { return quit; }); round++)
			{
				lock.unlock();
				if (bus->objects(seen))
				{
					for (const auto& [path, o] : seen)
						if (o.device && o.heard)
							listener({ Number(o.address), o.name, o.rssi, o.power });
				}
				// after sleep or when the adapter was turned off and on
				if (round % 10 == 9)
					Discover(*bus, adapter);
				lock.lock();
			}
		});
		return true;
	}

	void Scanner::stop()
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			quit = true;
		}
		wake.notify_all();
		if (thread.joinable())
			thread.join();
	}

	const char* Power(uint64_t address, int value, int& raw)
	{
		using Clock = std::chrono::steady_clock;
		Bus bus;
		Objects all;
		if (!bus.objects(all))
			return "bluetooth error";
		std::string device;
		for (const auto& [path, o] : all)
			if (o.device && Number(o.address) == address)
				device = path;
		if (device.empty())
			return "not reachable";

		std::string failure;
		Message connected(bus.call(device, "org.bluez.Device1", "Connect", 10000, &failure));
		if (!connected && failure != "org.bluez.Error.AlreadyConnected")
			return "not reachable";

		const char* result = "no power control found";
		for (const auto end = Clock::now() + std::chrono::seconds(6); Clock::now() < end; std::this_thread::sleep_for(std::chrono::milliseconds(100)))
		{
			if (!bus.objects(all))
				break;
			std::string characteristic;
			for (const auto& [path, o] : all)
				if (o.characteristic && o.uuid == PowerCharacteristic && path.rfind(device + "/", 0) == 0)
					characteristic = path;
			if (all[device].resolved && !characteristic.empty())
			{
				result = Exchange(bus, characteristic, value, raw);
				break;
			}
			if (all[device].resolved || !all[device].connected)
				break;
		}
		Message gone(bus.call(device, "org.bluez.Device1", "Disconnect", 3000));
		return result;
	}
}
